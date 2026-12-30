#!/usr/bin/env bash
set -euo pipefail

###############################################################################
# macOS Code Signing & Notarization for LogosBasecamp.app
#
# Supports modes:
#   --mode sign      - Sign only
#   --mode notarize  - Notarize only (requires pre-signed app)
#   --mode both      - Sign and notarize (default)
#
# Usage:
#   ./scripts/sign-and-notarize.sh [--dmg PATH] [--bundle PATH] [--output PATH] [--mode MODE] [--timeout TIMEOUT]
#
# Required env vars:
#   MACOS_CODESIGN_IDENT       - Developer ID Application identity
#   MACOS_NOTARY_ISSUER_ID     - App Store Connect API issuer ID
#   MACOS_NOTARY_KEY_ID        - App Store Connect API key ID
#   MACOS_NOTARY_KEY_FILE      - Path to .p8 AuthKey file
#   MACOS_KEYCHAIN_PASS        - Password for the .p12 certificate
#   MACOS_KEYCHAIN_FILE        - Path to the .p12 certificate file
###############################################################################

# Needed since Apple time server can sometimes timeout
codesign_with_retry() {
    local attempts=3
    local delay=15
    local i=1
    while (( i <= attempts )); do
        if codesign "$@"; then
            return 0
        fi
        echo "  codesign attempt ${i}/${attempts} failed, retrying in ${delay}s..."
        sleep "$delay"
        (( i++ ))
    done
    echo "ERROR: codesign failed after ${attempts} attempts"
    return 1
}

DMG_PATH=""
BUNDLE_PATH=""
OUTPUT_PATH=""
MODE="both"
TIMEOUT="30m"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --dmg)
      DMG_PATH="$2"
      shift 2
      ;;
    --bundle)
      BUNDLE_PATH="$2"
      shift 2
      ;;
    --output)
      OUTPUT_PATH="$2"
      shift 2
      ;;
    --mode)
      MODE="$2"
      shift 2
      ;;
    --timeout)
      TIMEOUT="$2"
      shift 2
      ;;
    *)
      echo "Unknown option: $1" >&2
      exit 1
      ;;
  esac
done

# Validate mode
if [[ ! "$MODE" =~ ^(sign|notarize|both)$ ]]; then
  echo "Error: --mode must be 'sign', 'notarize', or 'both'" >&2
  exit 1
fi

TEMP_DIR=$(mktemp -d)
CERTS_DIR="/Users/jenkins/certs"
mkdir -p "${CERTS_DIR}"
trap "rm -rf '${TEMP_DIR}' '${CERTS_DIR}'" EXIT

APP_BUNDLE="${TEMP_DIR}/LogosBasecamp.app"
CONTENTS="${APP_BUNDLE}/Contents"
ENTITLEMENTS="./app/macos/LogosBasecamp.entitlements"
# logos_host runs the modules, and some of them JIT (RandomX in monerod_module): only it gets allow-jit.
HOST_ENTITLEMENTS="./app/macos/logos_host.entitlements"
KEYCHAIN_NAME="build.keychain"
KEYCHAIN_DB_PATH="${HOME}/Library/Keychains/${KEYCHAIN_NAME}-db"

# Codesign options - hardened runtime required for notarization
CODESIGN_OPTS=(
    --force
    --timestamp
    --options runtime
    --keychain "${KEYCHAIN_DB_PATH}"
    --sign "${MACOS_CODESIGN_IDENT}"
)

# Determine APP_BUNDLE path and copy to writable temp directory
if [[ -n "$DMG_PATH" ]]; then
  [[ -f "$DMG_PATH" ]] || { echo "Error: DMG not found: $DMG_PATH" >&2; exit 1; }

  echo "Extracting DMG."
  MOUNT_POINT="${TEMP_DIR}/mnt"

  mkdir -p "$MOUNT_POINT"
  hdiutil attach -readonly -mountpoint "$MOUNT_POINT" "$DMG_PATH"
  cp -a "$MOUNT_POINT/LogosBasecamp.app" "$APP_BUNDLE"
  hdiutil detach "$MOUNT_POINT"
elif [[ -n "$BUNDLE_PATH" ]]; then
  [[ -d "$BUNDLE_PATH" ]] || { echo "Error: Bundle not found: $BUNDLE_PATH" >&2; exit 1; }

  echo "Copying bundle to temp directory."
  cp -a "$BUNDLE_PATH" "$APP_BUNDLE"
else
  [[ -d "./LogosBasecamp.app" ]] || { echo "Error: Bundle not found at ./LogosBasecamp.app" >&2; exit 1; }

  echo "Copying bundle to temp directory."
  cp -a "./LogosBasecamp.app" "$APP_BUNDLE"
fi

chmod -R u+w "$APP_BUNDLE"

###############################################################################
# SIGN MODE
###############################################################################
if [[ "$MODE" =~ ^(sign|both)$ ]]; then
  echo "Starting signing phase."

  ###############################################################################
  # 1. Remove all existing signatures
  ###############################################################################
  echo "Removing existing signatures..."
  find "${APP_BUNDLE}" -name "_CodeSignature" -exec rm -rf {} + 2>/dev/null || true

  ###############################################################################
  # 2. Set up a temporary keychain and import the certificate
  ###############################################################################
  echo "Setting up keychain at ${KEYCHAIN_DB_PATH}"
  security delete-keychain "${KEYCHAIN_DB_PATH}" 2>/dev/null || true
  security create-keychain -p "${MACOS_KEYCHAIN_PASS}" "${KEYCHAIN_DB_PATH}"
  security unlock-keychain -p "${MACOS_KEYCHAIN_PASS}" "${KEYCHAIN_DB_PATH}"
  security set-keychain-settings -lut 21600 "${KEYCHAIN_DB_PATH}"

  ###############################################################################
  # 3. Import Trust Chain from Apple
  ###############################################################################
  echo "Downloading Apple Trust Chain."
  curl -fsSL -o "${CERTS_DIR}/AppleRootCA-G2.cer"  https://www.apple.com/certificateauthority/AppleRootCA-G2.cer
  curl -fsSL -o "${CERTS_DIR}/AppleWWDRCAG2.cer"   https://www.apple.com/certificateauthority/AppleWWDRCAG2.cer
  curl -fsSL -o "${CERTS_DIR}/DeveloperIDG2CA.cer" https://www.apple.com/certificateauthority/DeveloperIDG2CA.cer

  echo "Importing Apple Trust Chain from local storage."
  for cert in \
      "${CERTS_DIR}/AppleRootCA-G2.cer" \
      "${CERTS_DIR}/AppleWWDRCAG2.cer" \
      "${CERTS_DIR}/DeveloperIDG2CA.cer"; do
      cert_name=$(basename "${cert}")
      if output=$(security import "${cert}" -k "${KEYCHAIN_DB_PATH}" -t cert 2>&1); then
          echo "  Imported: ${cert_name}"
      elif echo "${output}" | grep -q "already exists"; then
          echo "  Skipped (already in trust store): ${cert_name}"
      else
          echo "  ERROR importing ${cert_name}: ${output}"
          exit 1
      fi
  done

  # Ensure the system looks at our build keychain first
  security list-keychains -d user -s "${KEYCHAIN_DB_PATH}" /Library/Keychains/System.keychain

  ###############################################################################
  # 4. Import Identity and Set Permissions
  ###############################################################################
  echo "Extracting identity from P12."
  openssl pkcs12 -in "${MACOS_KEYCHAIN_FILE}" \
      -passin pass:"${MACOS_KEYCHAIN_PASS}" \
      -nodes -out "${TEMP_DIR}/cert_and_key.pem"

  echo "Importing identity from PEM."
  security import "${TEMP_DIR}/cert_and_key.pem" \
      -k "${KEYCHAIN_DB_PATH}" \
      -T /usr/bin/codesign

  # Allow codesign to access the key without UI prompts (required on Sequoia)
  security set-key-partition-list \
      -S apple-tool:,apple:,codesign: \
      -s -k "${MACOS_KEYCHAIN_PASS}" \
      "${KEYCHAIN_DB_PATH}"

  echo "Debug: Keychain contents"
  echo "Available identities in ${KEYCHAIN_DB_PATH}:"
  security find-identity -v "${KEYCHAIN_DB_PATH}" || echo "No identities found"

  echo "Re-unlocking keychain before signing."
  security unlock-keychain -p "${MACOS_KEYCHAIN_PASS}" "${KEYCHAIN_DB_PATH}"

  ###############################################################################
  # 5. Sign all dylibs (lib/logos-core/, libexec/lcn-qt-host/, modules/, plugins/,
  #    Frameworks/, Resources/qt/). The app holds no view library of a built-in app:
  #    those cannot be signed, and the launcher makes them. nix/macos-signed.py looks.
  ###############################################################################
  echo "Signing dylibs."
  while IFS= read -r dylib; do
      [[ -n "$dylib" ]] || continue
      echo "  Signing: ${dylib}"
      codesign_with_retry "${CODESIGN_OPTS[@]}" "$dylib" \
          || { echo "ERROR: failed to sign ${dylib}"; exit 1; }
  done < <(find \
      "${CONTENTS}/lib/logos-core" \
      "${CONTENTS}/libexec/lcn-qt-host" \
      "${CONTENTS}/modules" \
      "${CONTENTS}/PlugIns" \
      "${CONTENTS}/Frameworks" \
      "${CONTENTS}/Resources/qt" \
      -name '*.dylib' -type f 2>/dev/null | sort)

  ###############################################################################
  # 6. Sign Qt frameworks (binary first, then bundle - order within fw matters)
  ###############################################################################
  echo "Signing Qt frameworks."
  while IFS= read -r fw; do
      fw_name=$(basename "${fw}" .framework)
      fw_binary="${fw}/Versions/A/${fw_name}"

      if [[ -f "${fw_binary}" ]]; then
          echo "  Signing framework binary: ${fw_binary}"
          codesign_with_retry "${CODESIGN_OPTS[@]}" "${fw_binary}" \
              || { echo "ERROR: failed to sign ${fw_binary}"; exit 1; }
      fi

      echo "  Signing framework bundle: ${fw}"
      codesign_with_retry "${CODESIGN_OPTS[@]}" "${fw}" \
          || { echo "ERROR: failed to sign ${fw}"; exit 1; }
  done < <(find "${CONTENTS}/Frameworks" -name '*.framework' -type d -maxdepth 1 2>/dev/null | sort)

  ###############################################################################
  # 7. Sign executables in Contents/MacOS/ and Contents/libexec/logos-core/
  ###############################################################################
  echo "Signing executables."
  for exe in \
      "${CONTENTS}/MacOS/lcn-qt-host" \
      "${CONTENTS}/MacOS/logosd" \
      "${CONTENTS}/MacOS/logosctl" \
      "${CONTENTS}/MacOS/lcn-pkg" \
      "${CONTENTS}/MacOS/own-rules-reader" \
      "${CONTENTS}/MacOS/LogosBasecamp.bin" \
      "${CONTENTS}/MacOS/logos-basecamp" \
      "${CONTENTS}/MacOS/logos_host" \
      "${CONTENTS}/MacOS/ui-host" \
      "${CONTENTS}/MacOS/logoscore" \
      "${CONTENTS}/libexec/logos-core/logos-module-host" \
      "${CONTENTS}/libexec/logos-core/logos_keyholder" \
      "${CONTENTS}/libexec/logos-core/logos_remote"; do
      if [[ -f "${exe}" ]]; then
          ents="${ENTITLEMENTS}"
          if [[ "${exe}" == */logos_host || "${exe}" == */logos-module-host ]]; then
              ents="${HOST_ENTITLEMENTS}"
          fi
          echo "  Signing: ${exe}"
          codesign_with_retry "${CODESIGN_OPTS[@]}" --entitlements "${ents}" "${exe}" \
              || { echo "ERROR: failed to sign ${exe}"; exit 1; }
      fi
  done

  if [[ -f "${CONTENTS}/MacOS/LogosBasecamp" ]]; then
      echo "  Signing launcher: ${CONTENTS}/MacOS/LogosBasecamp"
      codesign_with_retry "${CODESIGN_OPTS[@]}" --entitlements "${ENTITLEMENTS}" "${CONTENTS}/MacOS/LogosBasecamp" \
          || { echo "ERROR: failed to sign launcher"; exit 1; }
  fi

  ###############################################################################
  # 7.5 [B1-B, G1270] Sign-Hash-Write-Sign Ordering:
  #     Hash the ALREADY-SIGNED libbasecamp_shell.dylib and write
  #     Contents/Resources/{trusted-native.list,embedder-module,shell-digest.json}
  #     BEFORE sealing the outer LogosBasecamp.app bundle!
  ###############################################################################
  if [[ -f "${CONTENTS}/lib/logos-core/libbasecamp_shell.dylib" ]]; then
      echo "Writing single-source shell digest from signed libbasecamp_shell.dylib."
      SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
      CONTRACTS_DIR="${CONTENTS}/Resources/share/logos-basecamp/contracts"
      if [[ ! -d "${CONTRACTS_DIR}" ]]; then
          CONTRACTS_DIR="${CONTENTS}/share/logos-basecamp/contracts"
      fi
      python3 "${SCRIPT_DIR}/write-shell-digest.py" \
          --shell-lib "${CONTENTS}/lib/logos-core/libbasecamp_shell.dylib" \
          --trusted-native-out "${CONTENTS}/Resources/trusted-native.list" \
          --embedder-module-out "${CONTENTS}/Resources/embedder-module" \
          --digest-json-out "${CONTENTS}/Resources/shell-digest.json" \
          --link-root "${CONTRACTS_DIR}/basecamp_shell_link.root" \
          --consent-root "${CONTRACTS_DIR}/consent_prompt.root" \
          --shell-root "${CONTRACTS_DIR}/basecamp_shell.root"
      rm -f "${CONTENTS}/MacOS/trusted-native.list" "${CONTENTS}/MacOS/embedder-module"
  fi

  ###############################################################################
  # 8. Sign the top-level app bundle (seals Contents/Resources/trusted-native.list
  #    and shell-digest.json into Contents/_CodeSignature/CodeResources!)
  ###############################################################################
  echo "Signing app bundle."
  codesign_with_retry "${CODESIGN_OPTS[@]}" --entitlements "${ENTITLEMENTS}" "${APP_BUNDLE}" \
      || { echo "ERROR: failed to sign app bundle"; exit 1; }

  ###############################################################################
  # 9. Verify code signature AND live sign-hash-write-sign digest seal
  ###############################################################################
  echo "Verifying signature."
  codesign --verify --deep --strict --verbose=2 "${APP_BUNDLE}" \
      || { echo "ERROR: Signature verification failed, aborting before notarization."; exit 1; }
  if [[ -f "${CONTENTS}/lib/logos-core/libbasecamp_shell.dylib" ]]; then
      python3 - "${CONTENTS}" <<'PY'
import json, os, subprocess, sys
c = sys.argv[1]
lib = os.path.join(c, "lib/logos-core/libbasecamp_shell.dylib")
tnl = os.path.join(c, "Resources/trusted-native.list")
sdj = os.path.join(c, "Resources/shell-digest.json")
em = os.path.join(c, "Resources/embedder-module")
live = subprocess.check_output(["b3sum", "--no-names", lib], text=True).strip()
meta = json.load(open(sdj, encoding="utf-8"))
if meta.get("digest") != live:
    sys.exit(f"ERROR: signed libbasecamp_shell.dylib digest {live} != shell-digest.json {meta.get('digest')}")
lines = [l.strip() for l in open(tnl, encoding="utf-8") if l.strip() and not l.strip().startswith("#")]
if lines != [f"basecamp_shell {live}"]:
    sys.exit(f"ERROR: trusted-native.list mismatch: {lines} vs basecamp_shell {live}")
if open(em, encoding="utf-8").read().strip() != "basecamp_shell":
    sys.exit("ERROR: Resources/embedder-module must name basecamp_shell")
print(f"  Verified signed shell digest seal: {live}")
PY
  fi
  if [[ -f "${CONTENTS}/libexec/logos-core/logos-module-host" ]]; then
      host_ents=$(codesign -d --entitlements - "${CONTENTS}/libexec/logos-core/logos-module-host" 2>/dev/null || true)
      grep -qF "com.apple.security.cs.allow-jit" <<<"${host_ents}" \
          || { echo "ERROR: logos-module-host is missing the allow-jit entitlement."; exit 1; }
  fi
  if [[ -f "${CONTENTS}/MacOS/lcn-qt-host" ]]; then
      qthost_ents=$(codesign -d --entitlements - "${CONTENTS}/MacOS/lcn-qt-host" 2>/dev/null || true)
      grep -qF "com.apple.security.cs.disable-library-validation" <<<"${qthost_ents}" \
          || { echo "ERROR: lcn-qt-host is missing disable-library-validation."; exit 1; }
  fi

  echo "Signing phase complete"
fi

# NOTARIZE MODE
###############################################################################
if [[ "$MODE" =~ ^(notarize|both)$ ]]; then
  echo "Starting notarization phase."

  ###############################################################################
  # 10. Create ZIP for notarization
  ###############################################################################
  echo "Creating ZIP for notarization."
  NOTARIZE_ZIP="${TEMP_DIR}/LogosBasecamp-$$.zip"
  ditto -c -k --keepParent "${APP_BUNDLE}" "${NOTARIZE_ZIP}"

  ###############################################################################
  # 11. Submit for notarization
  ###############################################################################
  echo "Submitting for notarization."
  xcrun notarytool submit "${NOTARIZE_ZIP}" \
      --issuer "${MACOS_NOTARY_ISSUER_ID}" \
      --key-id "${MACOS_NOTARY_KEY_ID}" \
      --key "${MACOS_NOTARY_KEY_FILE}" \
      --wait \
      --timeout "${TIMEOUT}" \
      || { echo "ERROR: notarytool submission failed or returned Invalid."; exit 1; }

  ###############################################################################
  # 14. Staple the notarization ticket
  ###############################################################################
  echo "Stapling notarization ticket."
  xcrun stapler staple "${APP_BUNDLE}" \
      || { echo "ERROR: stapler failed."; exit 1; }

  ###############################################################################
  # 12. Final verification
  ###############################################################################
  echo "Final verification."
  codesign --verify --deep --strict --verbose=2 "${APP_BUNDLE}" \
      || { echo "ERROR: Final signature verification failed."; exit 1; }
  spctl --assess --type execute --verbose=2 "${APP_BUNDLE}" \
      || { echo "ERROR: Final Gatekeeper check failed."; exit 1; }

  security delete-keychain "${KEYCHAIN_DB_PATH}" 2>/dev/null || true

  echo "Notarization phase complete"
fi

rm -rf result
mkdir result
cp -a "$APP_BUNDLE" result/
