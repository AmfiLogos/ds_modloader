//! Pin and update rules (owner, PLAN.md "Launcher"): the player stays on the pinned build; the launcher
//! switches to Steam's new build as soon as every enabled mod has a version for it. The previous copy is
//! kept for one more build. Pure functions: no disk, no network.
use anyhow::{bail, Result};
use serde::Serialize;
use std::collections::BTreeMap;

use crate::model::{Index, ModRelease, State};
use crate::worlds::{effective_mods, pinned_build, Which};

/// Highest version of `id` that supports `build` on `platform`.
pub fn pick<'a>(index: &'a Index, id: &str, build: &str, platform: &str) -> Option<&'a ModRelease> {
    index.mods.iter()
        .filter(|m| m.id == id && m.supports(build, platform))
        .max_by(|a, b| a.semver().cmp(&b.semver()))
}

/// The release of every enabled mod for `build`, or the ids that have none.
pub fn select(index: &Index, enabled: &[String], build: &str, platform: &str)
    -> std::result::Result<Vec<ModRelease>, Vec<String>> {
    let mut out = Vec::new();
    let mut missing = Vec::new();
    for id in enabled {
        match pick(index, id, build, platform) {
            Some(m) => out.push(m.clone()),
            None => missing.push(id.clone()),
        }
    }
    if !index.games.get(build).map_or(false, |g| g.contains_key(platform)) {
        missing.insert(0, "(game build not in the index)".into());
    }
    if missing.is_empty() { Ok(out) } else { Err(missing) }
}

/// `requires` ("id" or "id>=1.2.0") and `conflicts` ("id" or "id<2.0.0") inside one mod set.
pub fn check_set(set: &[ModRelease]) -> Result<()> {
    let by_id: BTreeMap<&str, &ModRelease> = set.iter().map(|m| (m.id.as_str(), m)).collect();
    for m in set {
        for r in &m.requires {
            let (id, req) = split_req(r)?;
            match by_id.get(id) {
                None => bail!("{} needs {} (not enabled)", m.name, r),
                Some(d) if !req.matches(&d.semver()) => bail!("{} needs {}, enabled is {}", m.name, r, d.version),
                _ => {}
            }
        }
        for c in &m.conflicts {
            let (id, req) = split_req(c)?;
            if let Some(d) = by_id.get(id) {
                if req.matches(&d.semver()) { bail!("{} and {} cannot be on together", m.name, d.name) }
            }
        }
    }
    Ok(())
}

fn split_req(s: &str) -> Result<(&str, semver::VersionReq)> {
    let i = s.find(|c: char| "<>=^~".contains(c)).unwrap_or(s.len());
    let (id, r) = s.split_at(i);
    let req = if r.trim().is_empty() { semver::VersionReq::STAR } else { semver::VersionReq::parse(r.trim())? };
    Ok((id.trim(), req))
}

#[derive(Debug, Clone, PartialEq, Serialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum Plan {
    /// Steam has no Dungeon Settlers and no copy exists.
    NoGame,
    /// Steam is downloading an update: wait (its files are half old, half new).
    SteamUpdating { active: Option<String> },
    /// First setup: build the copy for Steam's build.
    Setup { build: String },
    /// No copy yet and some enabled mods have no version for Steam's build.
    Blocked { build: String, missing: Vec<String> },
    /// Copy is on Steam's build.
    Current { build: String },
    /// Steam moved on, mods are not ready: keep playing on the pinned copy.
    Pinned { build: String, steam_build: String, waiting_for: Vec<String> },
    /// Steam moved on and every enabled mod has a version for it: build the new copy, keep the old one.
    Switch { from: String, to: String },
    /// Steam moved on, mods are not ready, and the pinned copy is gone. Options: turn the waiting mods off,
    /// or (later, optional) download the old build through Steam with the player's own login.
    Stuck { build: String, steam_build: String, waiting_for: Vec<String> },
}

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct Decision {
    pub plan: Plan,
    /// Copies the player may remove (asked first; never removed without a yes).
    pub removable: Vec<String>,
}

/// Plan for one profile (a world, or a new world). `copies` = builds with a copy on disk.
/// `steam_build` = None when Steam has no install. Each world is pinned on its own build.
pub fn decide(steam_build: Option<&str>, steam_updating: bool, state: &State, which: &Which, copies: &[String],
              index: &Index, platform: &str) -> Decision {
    let enabled = effective_mods(state, which);
    let pinned = pinned_build(state, which).map(String::from);
    let has = |b: &str| copies.iter().any(|c| c == b);
    let plan = if steam_updating {
        Plan::SteamUpdating { active: pinned.clone() }
    } else {
        match (steam_build, pinned.as_deref()) {
            (None, None) => Plan::NoGame,
            (None, Some(a)) => {
                if has(a) { Plan::Current { build: a.into() } } else { Plan::NoGame }
            }
            (Some(s), None) => match select(index, &enabled, s, platform) {
                Ok(_) => Plan::Setup { build: s.into() },
                Err(missing) => Plan::Blocked { build: s.into(), missing },
            },
            (Some(s), Some(a)) if s == a => {
                if has(a) { Plan::Current { build: a.into() } } else { Plan::Setup { build: s.into() } }
            }
            (Some(s), Some(a)) => match select(index, &enabled, s, platform) {
                Ok(_) => Plan::Switch { from: a.into(), to: s.into() },
                Err(missing) if has(a) => Plan::Pinned { build: a.into(), steam_build: s.into(), waiting_for: missing },
                Err(missing) => Plan::Stuck { build: a.into(), steam_build: s.into(), waiting_for: missing },
            },
        }
    };
    Decision { plan, removable: removable(state, copies) }
}

/// Copies no world needs: not the newest build, not the one before it, not any world's pinned build.
pub fn removable(state: &State, copies: &[String]) -> Vec<String> {
    let mut keep: Vec<&str> = [state.active_build.as_deref(), state.previous_build.as_deref()].into_iter().flatten().collect();
    keep.extend(state.worlds.values().filter_map(|w| w.build.as_deref()));
    copies.iter().filter(|c| !keep.contains(&c.as_str())).cloned().collect()
}

fn newer(a: &str, b: &str) -> bool {
    match (a.parse::<u64>(), b.parse::<u64>()) { (Ok(x), Ok(y)) => x > y, _ => a > b }
}

/// State after a Play on `to`: the world is pinned there; a newer build becomes the active one and the old
/// active build is kept as the previous one.
pub fn after_switch(state: &State, which: &Which, to: &str) -> State {
    let mut s = state.clone();
    if let Which::World(g) = which { s.worlds.entry(g.clone()).or_default().build = Some(to.into()); }
    match s.active_build.as_deref() {
        Some(a) if a == to || newer(a, to) => {}
        _ => { s.previous_build = s.active_build.take(); s.active_build = Some(to.into()); }
    }
    s
}
