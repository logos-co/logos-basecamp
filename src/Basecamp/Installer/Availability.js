.pragma library
.import "Types.js" as T
.import "Stages.js" as Stages

// Why a package can't be installed here, in words.

// A dev build installs only "-dev" variants; published packages are portable.
var portableBuildsUrl = "https://github.com/logos-co/logos-basecamp/#portable-builds"

// Whether `hostVariant` ("linux-x86_64-dev", …) is a dev build's.
function isDevBuild(hostVariant) {
    return (hostVariant || "").endsWith("-dev")
}

function notAvailableText(reason, hostVariant) {
    switch (reason) {
    case T.NotAvailableReason.NoVariantsPublished:
        return qsTr("No installable build is published for this package.")
    case T.NotAvailableReason.BuildFlavorMismatch:
        return isDevBuild(hostVariant)
            ? qsTr("Needs a portable build of Basecamp.")
            : qsTr("Not available for this build flavor (dev / portable / release).")
    case T.NotAvailableReason.PlatformMismatch:
        return qsTr("Not available for this platform.")
    case T.NotAvailableReason.NotOnLogosStorage:
        return qsTr("This version is not on Logos Storage, and the download source is set to Logos only.")
    case T.NotAvailableReason.NotOverHttp:
        return qsTr("This version has no HTTP download, and the download source is set to HTTP only.")
    }
    return qsTr("Not available")
}

// The empty state when every package is hidden as unavailable, as
// {title, subtitle}. `hostVariant` is this host's ("linux-x86_64", …) or "".
function nothingForThisPlatform(hostVariant) {
    if (isDevBuild(hostVariant)) {
        return {
            title: qsTr("Nothing installable on a dev build"),
            subtitle: qsTr("Published packages need a portable build of Basecamp.")
        }
    }
    return {
        title: qsTr("Nothing available for this platform"),
        subtitle: hostVariant
            ? qsTr("No configured repository publishes a build for %1.").arg(hostVariant)
            : qsTr("No configured repository publishes a build for this platform.")
    }
}

// The notice above the list on a dev build, as {severity, title, message}, or
// null. The link is text: sandboxed apps can't open URLs.
function devBuildNotice(hostVariant) {
    if (!isDevBuild(hostVariant)) return null
    return {
        severity: "info",
        title: qsTr("This is a dev build of Basecamp"),
        message: qsTr("It installs only dev packages, and published packages are portable. "
                      + "To install them, use a portable build: %1").arg(portableBuildsUrl)
    }
}

// A version range asked of a package, in words: ">=0.4.0" is "0.4.0 or
// newer". One with more than one comparator is quoted as written.
function rangeWords(range) {
    const r = (range || "").trim()
    if (r === "" || r === "*" || r === "x") return qsTr("any version")
    const m = /^(>=|<=|>|<|=)?\s*v?(\d[0-9A-Za-z.+-]*)$/.exec(r)
    if (!m) return Stages.fill(qsTr("a version matching “%1”"), r)
    switch (m[1]) {
    case ">=": return Stages.fill(qsTr("%1 or newer"), m[2])
    case ">":  return Stages.fill(qsTr("newer than %1"), m[2])
    case "<=": return Stages.fill(qsTr("%1 or older"), m[2])
    case "<":  return Stages.fill(qsTr("older than %1"), m[2])
    }
    return m[2]
}

// Who asks, each once: "Chat 0.4.0", "Chat Module 0.4.0".
function askers(needs) {
    const names = []
    for (const n of needs) {
        const shown = n.version ? Stages.fill("%1 %2", n.displayName || n.name, n.version)
                                : (n.displayName || n.name)
        if (names.indexOf(shown) < 0) names.push(shown)
    }
    return names
}

// "Chat 0.4.0", "Chat 0.4.0 and Chat Module 0.4.0".
function listed(names) {
    if (names.length <= 1) return names[0] || ""
    return Stages.fill(qsTr("%1 and %2"), names.slice(0, -1).join(", "), names[names.length - 1])
}

// `needs` grouped by the range asked, in the order first asked.
function byRange(needs) {
    const groups = []
    for (const n of needs) {
        const group = groups.find(g => g.range === n.range)
        if (group) group.needs.push(n)
        else groups.push({ range: n.range, needs: [n] })
    }
    return groups
}

// "Chat 0.4.0 and Chat Module 0.4.0 need Delivery Module 0.4.0 or newer."
function askSentence(group, pkg) {
    const who = askers(group.needs)
    return Stages.fill(who.length > 1 ? qsTr("%1 need %2 %3.") : qsTr("%1 needs %2 %3."),
                       listed(who), pkg, rangeWords(group.range))
}

// What keeps `p`, a package an install would bring (an entry of its
// details' `packages`), from being planned, in words; "" when nothing does.
// The library says why (`conflictCause`) and what asked it of which version
// (`needs`: each with `anyRelease`, whether any release fits that range, and
// `chosen`, whether the one planned does; `newestIn`, the repository whose
// releases those are).
function conflictText(p) {
    if (!p) return ""
    const needs = p.needs || []
    const pkg = p.displayName || p.name || ""
    const who = askers(needs)
    switch (p.conflictCause) {
    case "absent":
        return Stages.fill(who.length > 1 ? qsTr("%1 need %2, which none of your repositories has.")
                                          : qsTr("%1 needs %2, which none of your repositories has."),
                           listed(who), pkg)
    case "missing": {
        const asks = byRange(needs.filter(n => n.anyRelease === false))
            .map(g => askSentence(g, pkg)).join(" ")
        if (!p.newestIn) return asks
        return p.newestVersion
            ? Stages.fill(qsTr("%1 The newest in %2 is %3."), asks, p.newestIn, p.newestVersion)
            : Stages.fill(qsTr("%1 %2 has no release of it."), asks, p.newestIn)
    }
    case "incompatible": {
        const groups = byRange(needs)
        if (groups.length === 2) {
            const first = askers(groups[0].needs), second = askers(groups[1].needs)
            // Whole sentences, so a translation can order them as it must.
            const sentence = first.length > 1
                ? (second.length > 1 ? qsTr("%1 need %2 %3, but %4 need %5. No release fits both.")
                                     : qsTr("%1 need %2 %3, but %4 needs %5. No release fits both."))
                : (second.length > 1 ? qsTr("%1 needs %2 %3, but %4 need %5. No release fits both.")
                                     : qsTr("%1 needs %2 %3, but %4 needs %5. No release fits both."))
            return Stages.fill(sentence, listed(first), pkg, rangeWords(groups[0].range),
                               listed(second), rangeWords(groups[1].range))
        }
        return Stages.fill(qsTr("%1 No release of %2 fits them all."),
                           groups.map(g => askSentence(g, pkg)).join(" "), pkg)
    }
    case "picked":
        return byRange(needs.filter(n => n.chosen === false)).map(g => {
            const by = askers(g.needs)
            return Stages.fill(by.length > 1 ? qsTr("You picked %1 %2, but %3 need %4.")
                                             : qsTr("You picked %1 %2, but %3 needs %4."),
                               pkg, p.version || "", listed(by), rangeWords(g.range))
        }).join(" ")
    }
    return ""
}

// Why a plan can't be made, from the packages keeping it (a row's
// `blockedBy`, or the details' required packages that aren't found or
// conflict): who asks which version of what, a line each; "" for none. One
// with nothing more to say is still named.
function blockedText(blocking) {
    if (!blocking || blocking.length === 0) return ""
    const why = blocking.map(p => conflictText(p))
    if (why.every(t => t.length === 0))
        return qsTr("Some required packages could not be resolved. "
                    + "Adjust versions or check your repositories.")
    return blocking.map((p, i) => why[i]
                        || Stages.fill(qsTr("%1 couldn't be resolved."), p.displayName || p.name))
                   .join("\n")
}
