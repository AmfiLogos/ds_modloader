//! Multiplayer mod check on the launcher side. Only GAMEPLAY mods count: they are compared, hashed and
//! downloaded (from the signed index only, never from the host). CLIENT mods are never required from
//! others, never hashed, and each player keeps their own.
//! The in-game HELLO check (multiplayer mod, src/net) sends `modset_hash`; that part is in the MP source.
use anyhow::{bail, Result};
use serde::{Deserialize, Serialize};

use crate::decide::pick;
use crate::model::{Index, ModRelease, Scope};

#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
pub struct ModRef {
    pub id: String,
    pub version: String,
}

impl ModRef {
    pub fn of(m: &ModRelease) -> Self { ModRef { id: m.id.clone(), version: m.version.clone() } }
}

pub fn gameplay(mods: &[ModRelease]) -> Vec<&ModRelease> { mods.iter().filter(|m| m.scope == Scope::Gameplay).collect() }

/// One line per gameplay mod (the loader computes the same lines; recipe in `modset_hash`).
pub fn modset_lines(mods: &[ModRelease], build: &str, platform: &str) -> Vec<String> {
    let mut lines: Vec<String> = gameplay(mods).into_iter().map(|m| {
        let mut l = m.key();
        if let Some(p) = m.platforms.get(platform) {
            let mut shas: Vec<String> = p.files.iter().map(|f| f.sha256.to_ascii_lowercase()).collect();
            shas.sort();
            l.push(':');
            l.push_str(&shas.join(","));
            if let Some(ps) = p.patches.get(build) {
                let text: Vec<String> = ps.iter()
                    .map(|x| format!("{}|{}|{}|{}|{}", x.file, x.slice, x.offset, x.expect.to_ascii_lowercase(), x.new.to_ascii_lowercase()))
                    .collect();
                l.push(':');
                l.push_str(&crate::crypto::sha256_hex(text.join("\n").as_bytes()));
            }
        }
        l
    }).collect();
    lines.sort();
    lines
}

/// Gameplay mod-set hash. Recipe (the loader must match it byte for byte):
/// for each GAMEPLAY mod: `<id>@<version>`; if the mod has a part for this platform, add `:` + the sha256 of
/// its files (lowercase hex, sorted, joined by `,`; empty when it has no files); if it has byte patches for
/// this build, add `:` + sha256 hex of the patch lines `file|slice|offset|expect|new` (manifest order,
/// lowercase hex bytes, joined by `\n`). Sort the lines (byte order), join by `\n`, sha256, lowercase hex.
/// No mods: sha256 of the empty string.
pub fn modset_hash(mods: &[ModRelease], build: &str, platform: &str) -> String {
    crate::crypto::sha256_hex(modset_lines(mods, build, platform).join("\n").as_bytes())
}

/// The host's rule for a match (set per world). Shown in the lobby / PvP screens.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize, Default)]
#[serde(rename_all = "lowercase")]
pub enum MatchRule {
    /// "Allow mods": the host's gameplay mods are required; joiners get them from the signed index.
    #[default]
    Mods,
    /// "Vanilla check": nobody may run a gameplay mod. Client mods are still allowed.
    Vanilla,
}

/// What a host announces: the rule, its gameplay mods and their hash. In-game code reads it from the
/// session file (`session_file`) and sends it in HELLO.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct HostOffer {
    pub rule: MatchRule,
    pub gameplay: Vec<ModRef>,
    pub modset: String,
}

/// Host side: a vanilla match cannot be hosted with gameplay mods on.
pub fn host_offer(rule: MatchRule, mods: &[ModRelease], build: &str, platform: &str) -> Result<HostOffer> {
    let g: Vec<ModRef> = gameplay(mods).into_iter().map(ModRef::of).collect();
    if rule == MatchRule::Vanilla && !g.is_empty() {
        bail!("This match is vanilla only: turn off {}", names(&gameplay(mods)));
    }
    Ok(HostOffer { rule, gameplay: g, modset: modset_hash(mods, build, platform) })
}

fn names(ms: &[&ModRelease]) -> String { ms.iter().map(|m| m.name.as_str()).collect::<Vec<_>>().join(", ") }

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct JoinPlan {
    pub rule: MatchRule,
    /// The mod set to start with for this game: the host's gameplay mods (none in a vanilla match) + my own
    /// client mods. Starting with this set is the "one click" fix.
    pub mods: Vec<ModRelease>,
    /// Host gameplay mods I do not have in this version (download from the signed index).
    pub download: Vec<ModRef>,
    /// My gameplay mods that are off for this game.
    pub turned_off: Vec<ModRef>,
    /// What to tell the player before the switch (vanilla match with my gameplay mods on).
    pub message: Option<String>,
}

/// `host` = the host's offer (as sent by the host). In a Mods match every gameplay entry must be in the signed
/// index for this build and platform; entries the index marks as client are ignored (a host cannot make a
/// client mod required). In a Vanilla match my gameplay mods are refused and the plan is my client mods only.
pub fn plan_join(host: &HostOffer, mine: &[ModRelease], index: &Index, build: &str, platform: &str) -> Result<JoinPlan> {
    if host.rule == MatchRule::Vanilla {
        if !host.gameplay.is_empty() { bail!("the host sent a vanilla match with gameplay mods: refused") }
        let off = gameplay(mine);
        let message = (!off.is_empty()).then(|| format!("This match is vanilla only: turn off {}", names(&off)));
        let turned_off = off.into_iter().map(ModRef::of).collect();
        let mods = mine.iter().filter(|m| m.scope == Scope::Client).cloned().collect();
        return Ok(JoinPlan { rule: host.rule, mods, download: vec![], turned_off, message });
    }
    let host = &host.gameplay;
    let mut mods = Vec::new();
    let mut download = Vec::new();
    for r in host {
        let Some(m) = index.mods.iter().find(|m| m.id == r.id && m.version == r.version) else {
            bail!("the host uses {} {}, which is not in the signed mod list", r.id, r.version);
        };
        if m.scope == Scope::Client { continue }
        if !m.supports(build, platform) { bail!("{} {} has no version for build {build} on this computer", m.name, m.version) }
        if !mine.iter().any(|x| x.id == m.id && x.version == m.version) { download.push(r.clone()) }
        mods.push(m.clone());
    }
    let turned_off = gameplay(mine).into_iter().filter(|m| !mods.iter().any(|x| x.id == m.id)).map(ModRef::of).collect();
    for m in mine.iter().filter(|m| m.scope == Scope::Client) {
        // my client mod, in the version for this build
        if let Some(c) = pick(index, &m.id, build, platform) { mods.push(c.clone()) }
    }
    Ok(JoinPlan { rule: MatchRule::Mods, mods, download, turned_off, message: None })
}
