.pragma library

// What the person's own access rules (`own-changes`) do in this run, in words: the same in the notice and on the page
// Permissions. `facts` is what ownRulesNow() and ownRulesNews() give (app/lcn/OwnRulesNews.h).

function title(facts) {
    if (!facts || facts.readable === false)
        return qsTr("Your own rules")
    const apps = facts.apps || []
    const gone = apps.filter(a => a.stay + a.wait > 0).length
    if (gone > 0 && gone === apps.length && (facts.grown || []).length === 0)
        return gone === 1 ? qsTr("One of your apps is not installed, but has rules") : qsTr("%1 apps are not installed, but have rules").arg(gone)
    return apps.length + (facts.grown || []).length + (facts.asBefore || 0) + (facts.refused || 0) + (facts.unmatched || 0) > 0 ? qsTr("Some of your own rules do less than they say") : qsTr("Your own rules")
}

// Two sentences at most for one app: what forbids, and what allows.
function ofApp(a) {
    const out = []
    if (a.stay > 0)
        out.push((a.stay === 1 ? qsTr("the rule that forbids something stays in force.") : qsTr("the %1 rules that forbid something stay in force.").arg(a.stay))
                 + (a.oneVersion > 0 ? " " + (a.oneVersion === a.stay ? qsTr("It holds for the version that you had.") : qsTr("%1 of them for the version that you had.").arg(a.oneVersion)) : ""))
    if (a.former > 0)
        out.push(qsTr("it is another version now than the one that your rule forbids something about. The rule does not cover it."))
    if (a.wait > 0)
        out.push(a.wait === 1 ? qsTr("the rule that allows something waits until the same app, from the same publisher, is installed again.")
                              : qsTr("the %1 rules that allow something wait until the same app, from the same publisher, is installed again.").arg(a.wait))
    if (a.another > 0)
        out.push(qsTr("it is installed, but signed with another key than when you allowed this. That is so after its publisher changed the key, and also if the app comes from somebody else. If you trust it, replace the line in own-changes by the one in logs/launcher.log."))
    if (a.several > 0)
        out.push(qsTr("this session has had more than one app of this name. What you allowed waits until the line says which one you mean: logs/launcher.log has it."))
    if (a.unknown > 0)
        out.push(qsTr("nobody knows who signed it, so what you allowed waits."))
    return out.map((s, i) => i === 0 ? a.app + ": " + s : s.charAt(0).toUpperCase() + s.slice(1)).join(" ")
}

function lines(facts, most) {
    if (!facts || facts.readable === undefined)
        return []
    if (facts.readable === false)
        return [facts.allWait ? qsTr("Basecamp cannot read what your rules cover. Your apps open after a restart of Basecamp.")
                              : qsTr("Basecamp cannot read what your rules cover. An app that you install now opens after a restart of Basecamp.")]
    const out = []
    const apps = facts.apps || []
    const shown = apps.slice(0, most > 0 ? most : apps.length)
    for (const a of shown) out.push(ofApp(a))
    if (apps.length > shown.length)
        out.push(qsTr("And %1 more.").arg(apps.length - shown.length))
    const grown = facts.grown || []
    const named = grown.slice(0, most > 0 ? most : grown.length)
    for (const a of named)
        out.push(qsTr("%1: this version has a module or a contract that no version before it had. Your rule is for another one of that app and does not cover it. logs/logosd.log has the rule.").arg(a))
    if (grown.length > named.length)
        out.push(qsTr("And %1 more.").arg(grown.length - named.length))
    if (facts.asBefore > 0)
        out.push(facts.asBefore === 1 ? qsTr("This version cannot read one of your rules. What it gave last still holds.")
                                      : qsTr("This version cannot read %1 of your rules. What they gave last still holds.").arg(facts.asBefore))
    if (facts.refused > 0)
        out.push(facts.refused === 1 ? qsTr("logosd does not take one of your rules, so it does not hold.")
                                     : qsTr("logosd does not take %1 of your rules, so they do not hold.").arg(facts.refused))
    if (facts.unmatched > 0)
        out.push(facts.unmatched === 1 ? qsTr("One of your rules forbids something about a contract or a module that Basecamp finds in none of the apps that it has listed. It holds none of these back. logs/launcher.log names it.")
                                       : qsTr("%1 of your rules forbid something about a contract or a module that Basecamp finds in none of the apps that it has listed. They hold none of these back. logs/launcher.log names each.").arg(facts.unmatched))
    if (facts.taken > 0)
        out.push(facts.taken === 1 ? qsTr("A rule that forbids something was set by hand. It is in own-changes now, and holds.")
                                   : qsTr("%1 rules that forbid something were set by hand. They are in own-changes now, and hold.").arg(facts.taken))
    if (facts.gone > 0)
        out.push(facts.gone === 1 ? qsTr("A rule that allowed something was set by hand. It does not hold any more. logs/launcher.log has the line for it.")
                                  : qsTr("%1 rules that allowed something were set by hand. They do not hold any more. logs/launcher.log has the lines for them.").arg(facts.gone))
    if (facts.backAgain > 0)
        out.push(facts.backAgain === 1 ? qsTr("A rule of Basecamp's that was taken out is there again. logs/launcher.log has the line that forbids what it allows.")
                                       : qsTr("%1 rules of Basecamp's that were taken out are there again. logs/launcher.log has the lines that forbid what they allow.").arg(facts.backAgain))
    if (out.length > 0)
        out.push(qsTr("To change your rules, edit own-changes in %1.").arg(facts.folder || ""))
    return out
}
