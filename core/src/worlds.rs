//! Mods per world. A world = one campaign, identified by `CampaignSaveHeader.CampaignGuid` in its save
//! files (the same guid is in the save file names). Saves are only READ here.
use anyhow::{Context, Result};
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

use crate::model::{Index, State, WorldProfile};

/// Which profile a Play uses.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "kind", content = "guid", rename_all = "snake_case")]
pub enum Which {
    /// A new campaign: the `new_world` profile.
    New,
    World(String),
}

#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct SaveInfo {
    pub guid: String,
    pub clan: String,
    pub combat_difficulty: i64,
    pub management_difficulty: i64,
    pub save_time: String,
    pub file: PathBuf,
}

#[derive(Deserialize)]
#[serde(rename_all = "PascalCase")]
struct Header {
    campaign_guid: String,
    #[serde(default)]
    clan_name: String,
    #[serde(default)]
    combat_difficulty: i64,
    #[serde(default)]
    management_difficulty: i64,
    #[serde(default)]
    save_time: String,
}

#[derive(Deserialize)]
struct SaveHead {
    #[serde(rename = "CampaignSaveHeader")]
    header: Header,
}

/// The newest save of every world in `<data>/Saves`.
pub fn scan_saves(data_dir: &Path) -> Vec<SaveInfo> {
    let mut by: BTreeMap<String, SaveInfo> = BTreeMap::new();
    let Ok(rd) = std::fs::read_dir(data_dir.join("Saves")) else { return vec![] };
    for e in rd.flatten() {
        let p = e.path();
        let name = p.file_name().and_then(|n| n.to_str()).unwrap_or("");
        if !name.ends_with(".json") || name.starts_with("mp_sync") { continue }
        let Ok(h) = read_header(&p) else { continue };
        let s = SaveInfo { guid: h.campaign_guid, clan: h.clan_name, combat_difficulty: h.combat_difficulty,
                           management_difficulty: h.management_difficulty, save_time: h.save_time, file: p };
        match by.get(&s.guid) {
            Some(o) if o.save_time >= s.save_time => {}
            _ => { by.insert(s.guid.clone(), s); }
        }
    }
    by.into_values().collect()
}

fn read_header(p: &Path) -> Result<Header> {
    let f = std::fs::File::open(p)?;
    let h: SaveHead = serde_json::from_reader(std::io::BufReader::new(f)).with_context(|| format!("{}", p.display()))?;
    Ok(h.header)
}

/// Mod ids a profile turns on: its own mods, then the members of its groups, then its custom difficulty.
pub fn effective_mods(state: &State, which: &Which) -> Vec<String> {
    let (mods, groups, diff): (&[String], &[String], Option<&String>) = match which {
        Which::New => (&state.new_world, &[], None),
        Which::World(g) => match state.worlds.get(g) {
            Some(w) => (&w.mods, &w.groups, w.custom_difficulty.as_ref()),
            None => (&state.new_world, &[], None),
        },
    };
    let mut out: Vec<String> = Vec::new();
    let mut add = |id: &String| if !out.contains(id) { out.push(id.clone()) };
    mods.iter().for_each(&mut add);
    for g in groups { if let Some(m) = state.groups.get(g) { m.iter().for_each(&mut add) } }
    if let Some(d) = diff { add(d) }
    out
}

/// The build a profile is pinned to (a new world uses the newest build in use).
pub fn pinned_build<'a>(state: &'a State, which: &Which) -> Option<&'a str> {
    match which {
        Which::World(g) => state.worlds.get(g).and_then(|w| w.build.as_deref()).or(state.active_build.as_deref()),
        Which::New => state.active_build.as_deref(),
    }
}

/// Worlds found in the saves that the launcher does not know yet get the profile they were created with
/// (`created_with`: the new-world mods of the copy that made them). A save on a custom difficulty
/// (CombatDifficulty above the stock 4) gets the mod that adds that difficulty. Returns the new guids.
pub fn register_worlds(state: &mut State, saves: &[SaveInfo], created_with: &[String], build: Option<&str>,
                       index: Option<&Index>) -> Vec<String> {
    let mut added = Vec::new();
    let new_modset = state.new_world_modset.clone();
    for s in saves {
        let custom = index.and_then(|i| crate::difficulty::mod_for_value(i, s.combat_difficulty));
        let w = state.worlds.entry(s.guid.clone()).or_insert_with(|| {
            added.push(s.guid.clone());
            WorldProfile { name: s.clan.clone(), mods: created_with.to_vec(), build: build.map(Into::into),
                           modset: new_modset.clone(), ..Default::default() }
        });
        if w.name.is_empty() { w.name = s.clan.clone(); }
        if w.custom_difficulty.is_none() { w.custom_difficulty = custom; }
    }
    added
}

/// Turn one mod on or off for a profile.
pub fn set_mod(state: &mut State, which: &Which, id: &str, on: bool) {
    let list = match which {
        Which::New => &mut state.new_world,
        Which::World(g) => &mut state.worlds.entry(g.clone()).or_default().mods,
    };
    list.retain(|x| x != id);
    if on { list.push(id.into()); }
}

/// Apply (or take off) a group for a profile. For a new world the group's members are copied in.
pub fn set_group(state: &mut State, which: &Which, group: &str, on: bool) {
    match which {
        Which::New => {
            let members = state.groups.get(group).cloned().unwrap_or_default();
            for m in members { set_mod(state, which, &m, on) }
        }
        Which::World(g) => {
            let w = state.worlds.entry(g.clone()).or_default();
            w.groups.retain(|x| x != group);
            if on { w.groups.push(group.into()); }
        }
    }
}
