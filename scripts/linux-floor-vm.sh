#!/usr/bin/env bash
# linux-floor-vm.sh <AppImage> <work folder>: CI's job `linux-floor` on a machine of ours, in a new virtual one.
#
# Ubuntu 26.04 as Ubuntu gives it out, with the packages of nix/host-libraries.txt and what the check itself needs. It has no Nix. On a
# machine with Nix a program that looks for a file in the Nix store finds it, so there linux-floor-check.sh misses that fault.
# What the check leaves in its folder, but for the unpacked AppImage, comes back to <work folder>/out. Exits as the check does.
# The work folder's `vm` and `out` are made new at each run.
#
# Needs: x86-64, KVM (the group `kvm`), qemu, python3, curl; 4 processors, 6 GB of memory, 12 GB of disk. The image is fetched once, to
# IMAGES or the work folder, and held each time to the list of sums that Ubuntu's server has beside it: whoever has that server can
# choose both, and the new machine reaches what listens on this one's loopback. The folder there moves on with each of Ubuntu's releases.
set -euo pipefail
usage="usage: linux-floor-vm.sh <AppImage> <work folder>"
app=$(realpath "${1:?$usage}"); mkdir -p "${2:?$usage}"; w=$(realpath "$2")
here=$(dirname "$(realpath "$0")")
[ "$(uname -m)" = x86_64 ] && [ -w /dev/kvm ] || { echo "linux-floor-vm: x86-64 with KVM is needed" >&2; exit 64; }
image=ubuntu-26.04-server-cloudimg-amd64.img from=https://cloud-images.ubuntu.com/releases/26.04/release
images=$(realpath "${IMAGES:-$w}")

rm -rf "$w/vm" "$w/out"; mkdir -p "$w/vm/seed" "$w/vm/in/nix" "$w/out"; cd "$w/vm"
curl -fsSL "$from/SHA256SUMS" -o sums
same() { (cd "$images" && grep " \*$image\$" "$w/vm/sums" | sha256sum -c --status); }
[ -f "$images/$image" ] && same || curl -fSL --no-progress-meter "$from/$image" -o "$images/$image"
same || { echo "linux-floor-vm: $image is not the one of Ubuntu's list" >&2; exit 1; }
qemu-img create -q -f qcow2 -b "$images/$image" -F qcow2 disk.qcow2 20G

# In by one disk and out by another, each a bare tar.
cp -r "$here" in/scripts; cp "$here/../nix/host-libraries.txt" in/nix/; cp --reflink=auto "$app" in/app.AppImage
tar -cf in.tar -C in . && rm -r in; truncate -s 1G out.tar
cat > seed/user-data <<'IN'
#!/bin/bash
# The new machine runs this once, as root. What it says goes to a file: the login prompt takes the console away from a program.
mkdir -p /floor/out; cd /floor; exec > out/said.txt 2>&1
trap 'tar -cf /dev/disk/by-id/virtio-floor-out -C out --exclude=./squashfs-root .; poweroff' EXIT
tar -xf /dev/disk/by-id/virtio-floor-in --no-same-owner; chmod +x app.AppImage; useradd -m floor; chown floor out
export DEBIAN_FRONTEND=noninteractive
{ apt-get update && apt-get install -y --no-install-recommends $(scripts/linux-floor-check.sh --packages); } > apt.txt 2>&1 || { tail -5 apt.txt; exit; }
ls -d /nix 2>/dev/null || echo "$(. /etc/os-release; echo "$PRETTY_NAME"), no /nix"
su floor -c 'cd /floor && scripts/linux-floor-check.sh /floor/app.AppImage /floor/out'
echo $? > out/ended
IN
echo "instance-id: floor" > seed/meta-data; : > seed/vendor-data; : > seed/network-config
python3 -u -m http.server -b 127.0.0.1 -d seed 0 > http.txt 2>&1 & http=$!
trap 'kill $http 2>/dev/null || true; rm -f disk.qcow2 in.tar out.tar' EXIT
until port=$(grep -oE 'port [0-9]+' http.txt | cut -d' ' -f2) && [ -n "$port" ]; do kill -0 $http; sleep 0.2; done

timeout "${SECONDS_AT_MOST:-1800}" qemu-system-x86_64 -enable-kvm -cpu host -smp 4 -m 6G -display none -monitor none -no-reboot -serial file:console.txt \
  -nic user,model=virtio-net-pci -smbios "type=1,serial=ds=nocloud;s=http://10.0.2.2:$port/" \
  -drive file=disk.qcow2,if=none,id=root -device virtio-blk-pci,drive=root,bootindex=0 \
  -drive file=in.tar,format=raw,if=none,id=in,readonly=on -device virtio-blk-pci,drive=in,serial=floor-in \
  -drive file=out.tar,format=raw,if=none,id=out -device virtio-blk-pci,drive=out,serial=floor-out || echo "linux-floor-vm: qemu ended with $?" >&2
tar -xf out.tar -C ../out 2>/dev/null && [ -s ../out/said.txt ] || { echo "linux-floor-vm: nothing came back; the end of $w/vm/console.txt:" >&2; tail -n 15 console.txt >&2; exit 1; }
cat ../out/said.txt; exit "$(cat ../out/ended 2>/dev/null || echo 1)"
