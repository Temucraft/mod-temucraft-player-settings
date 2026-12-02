# mod-temucraft-player-settings

Every player picks his own rates and options in one window. Open it with `.temucraft settings`.

With the Temucraft client (mod-temucraft-client-version) that is the **Temucraft Settings** window: every choice of
every module on one screen, with switches, lists and sliders (see "The Temucraft Settings window" below). Without it,
or with `.temucraft settings menu`, it is the gossip window described here.

## What players can change

| Page | Setting | Range |
|---|---|---|
| Experience rates | Gain experience | on / off (off: quests give money instead, as at the top level) |
| | Kill, quest, dungeon finder quest, exploration and pet experience | 0 to 3 |
| Battleground kill experience | Alterac Valley, Warsong Gulch, Arathi Basin, Eye of the Storm, Strand of the Ancients, Isle of Conquest | 0 to 3 |
| Rested experience | In game, offline in an inn or city, offline outside, most rested experience stored | Blizzard's default to our recommended value |
| Regeneration | Health and mana regeneration, rage and runic power loss out of combat | Blizzard's default to our recommended value |
| Main | Reputation gain | 0 to 2 |
| Main | Spell pushback | Server default, Vanilla/TBC, Wrath, Retail (no pushback) |
| Main | Join the World channel at login | on / off |
| Main | Combat skills always at the maximum for my level | off = level them by use (the normal game) / on = always at max (also `.temucraft settings combatskills max\|use`) |
| Main | Arachnophobia Mode (spiders look like crabs) | off (default) / on: spiders, nerubians, crypt fiends and spider mounts are shown as crabs, makrura, wasps and a crab mount, only to you (also `.temucraft settings arachnophobia on\|off`) |
| Main | Ask before teleports and portals | on (default) / off: "Teleport to: <where>" Accept/Cancel before gossip teleports, city, dungeon and mage portals (also `.temucraft settings prompts teleports on\|off`) |
| Main | Ask before opening chests | off (default) / on: "Open: <chest>" Accept/Cancel (`.temucraft settings prompts chests on\|off`) |
| Main | Remind me that prompts can be turned off | on (default) / off: one chat line per login at the first prompt (`.temucraft settings prompts reminder on\|off`) |
| Main | Ride the other faction's mounts I own | off (default) / on; only shown while mod-temucraft-account-wide refuses other-faction mounts (`Temucraft.AccountWide.Mounts.OwnFactionOnly`); also `.temucraft settings othermounts on\|off` |
| Main | Go to the nearest graveyard | button (also `.temucraft graveyard`); alive or dead, anywhere by default (conf) |

- **Account or character:** the top line of the window says where changes are saved. A character uses its own value,
  then the account's, then the server's. Every line shows the value in use and where it comes from.
- **Relative to the server:** a player who picks 2 while the server runs 1 gets twice the normal amount; with the
  server on 2, picking 1 halves it. Ranges and the quick picks are in the conf.
- **Typing a value:** "Type a value" opens a box; any number in the range works (1.25, 2,5 ...).

## How it works

- Experience: `OnPlayerGiveXP` (kills, battleground kills by map, quests, exploration). Hunter pets: the extra pet
  experience is given right away; a lower pick is taken back on the next update.
- Rested experience: the part the core adds in game or while offline is scaled to the player's rate; the stored
  amount is capped at the player's maximum.
- Regeneration: two hidden passive server-side spells (1269900, 1269901) whose amounts are the percent change.
- Reputation: gains (not losses) are scaled in `OnPlayerReputationChange`.
- Spell pushback: the choice is stored on the player and read by mod-temucraft-classes (`TemucraftPlayerSettings.h`).
- Graveyard button: the nearest graveyard on the same map that `graveyard_zone` links to the player's faction or to
  both; where there is none (most instances), the graveyard the core would use. `Temucraft.PlayerSettings.Graveyard.*`
  decides alive / dead / anywhere and a cooldown. Alive players can't use it in combat, flying or on a transport.
- Combat skills: with the setting on, every weapon skill the character has (Unarmed included) and Defense are raised
  to their maximum for his level at login, on every level, when he turns it on and when he learns a new weapon skill.
  Professions, secondary skills, languages and riding are never touched. Turning it off keeps the values he has
  (they then go up by use again as the level rises). `Temucraft.PlayerSettings.CombatSkills.Max.Default` is what a
  player who never picked gets; `Temucraft.PlayerSettings.CombatSkills.PlayerChoice = 0` hides the line and gives
  everybody the server's value. The core's `AlwaysMaxWeaponSkill` (worldserver.conf) still maxes them for everybody.
- Prompts: the three choices are stored on the player at login and on every change (`TemucraftPlayerSettings.h`);
  mod-temucraft shows the prompts (its `TemucraftPrompts.cpp` and README) and the modules with teleport menus use
  the same header. Turned off, gossip lines come without the popup and portals work at once. Defaults and whether
  players may change them: `Temucraft.PlayerSettings.TeleportConfirm.*`, `.ChestConfirm.*`, `.PromptReminder.*`
  (`PlayerChoice = 0` hides the line and gives everybody the default). The graveyard button asks too
  ("Teleport to: the nearest graveyard"); the typed `.temucraft graveyard` doesn't.
- Arachnophobia Mode (like retail's Accessibility option): `TemucraftArachnophobia.cpp`. When the server builds a
  unit's values for a player who has it on (`UnitScript::OnPatchValuesUpdate`, no core change), the display id, native
  display id and mount display id are replaced from the world table `mod_temucraft_arachnophobia`, and the object
  scale sent to him is multiplied by the row's `scale`, so the crab is as big as the spider was. Only his packets
  change: everybody else sees the spider, and the creature's real size, reach, hit box and spells stay the same.
  Groups (made from the model paths in the DBCs by `tools/make_arachnophobia_sql.py`): spiders (bone, crystal, fire,
  lava, shale, spider demons, spiderlings) -> crabs; giant spiders, tarantulas, Beth'tilac-type bosses -> big (deep sea)
  crabs; mechanical spiders (spider tanks, mechanical spider pets) -> hermit crab; nerubians, crypt fiends, crypt lords,
  dryders -> makrura (lobstrok); flying nerubians -> wasps (no skitterfly in 3.3.5); spider mounts -> crab mount.
  It covers everything that is a unit: creatures, bosses, companion and hunter pets, players in a spider form, mounts.
  Not: webs, spell effects, icons, loading screens, the model in the companion/mount journal and portraits drawn from
  the creature cache. Turning it on or off sends the swapped units in view again, so they change at once.
  `Temucraft.PlayerSettings.Arachnophobia.Default` / `.PlayerChoice`. The client's Options window (Accessibility >
  General) sends `.temucraft settings arachnophobia on|off` and reads the plain reply "Arachnophobia Mode: on|off".
  New spider displays: run `python3 tools/make_arachnophobia_sql.py <CreatureDisplayInfo.dbc> <CreatureModelData.dbc>
  data/sql/db-world/base/mod_temucraft_arachnophobia.sql` again.
- World channel: joined at login. Set `AllowTwoSide.Interaction.Channel = 1` so both factions share it.
- Deleted characters: a character deleted for good (`OnPlayerDeleteFromDB`, in the same transaction as the core's own deletes; not a `CharDelete.Method = 1` unlink, which can be restored)
  takes its own settings with it (`mod_temucraft_player_settings` rows with `scope` 1); the account's rows (`scope` 0)
  stay. `data/sql/db-characters/base/mod_temucraft_player_settings_character_cleanup.sql` removes rows of characters
  deleted before; safe to run again.

## The Temucraft Settings window

One window in the client (`TemucraftSettings.lua` in mod-temucraft-client-version) for every choice a player may make,
not only this module's. Categories on the left (Gameplay, Combat, Accessibility, Scaling and difficulty, Prompts,
Experience, Rest and regeneration), switches, lists, sliders and buttons on the right. A change is sent at once, the
server checks it the same way as the text command, and a short chat line says what it is now.

- **Open it:** Esc > Temucraft Settings, Options > Gameplay > Temucraft, `/tsettings`, or `.temucraft settings` (with
  the new client the command opens the window; `.temucraft settings menu` always gives the gossip window). The other
  text commands (`.temucraft settings prompts ...`, `.temucraft reagents on` ...) work as before.
- **Locked:** a choice the server doesn't let players change (`PlayerChoice = 0`, `AllowChoice = 0`, min = max) or that
  the player has no RBAC permission for is shown greyed with "The server decides". Choices that make no sense on this
  server are left out (other-faction mounts while every mount works, Arachnophobia Mode without its world table).
- **RBAC:** the window itself needs 103850 (like `.temucraft settings`); each choice also needs the permission of its
  own text command (103851 graveyard, 102050 reagents, 101950 / 101951 auto-learn, 104402 / 104403 difficulty).
- **Reopens when updated:** every choice has a settings version (`since`). The window remembers the highest version
  the account saw (TemucraftStore, `ui.settings.seen`). When the server has a higher one, the window opens by itself
  after login, after the other first-login prompts, and marks the added or changed choices "New".

### Which choices are in it

| Window id | Module | Category | Kind | Text command |
|---|---|---|---|---|
| `save_for` | this one | Gameplay | list: whole account / this character | (the gossip window's top line) |
| `rep_gain`, `world_channel`, `other_mounts` | this one | Gameplay | slider, switch, switch | `.temucraft settings othermounts` |
| `reagents` | mod-temucraft-classes | Gameplay | switch | `.temucraft reagents on\|off` |
| `autolearn` | mod-temucraft-auto-learn | Gameplay | switch | `.temucraft autolearn on\|off` |
| `graveyard` | this one | Gameplay | button | `.temucraft graveyard` |
| `client.tutorials` | the client itself | Gameplay > Help | switch | `/ttutorial on\|off` |
| `combat_max`, `pushback` | this one | Combat | switch, list | `.temucraft settings combatskills` |
| `arachnophobia` | this one | Accessibility | switch | `.temucraft settings arachnophobia` |
| `dscale_mode` | mod-dynamic-scaling | Scaling and difficulty | list: No Scaling / Simple / Advanced | `.scaling` |
| `difficulty.*` (17) | mod-dynamic-scaling | Scaling and difficulty | sliders | `.temucraft difficulty set\|reset` |
| `prompt_teleport`, `prompt_chest`, `prompt_remind` | this one | Prompts | switches | `.temucraft settings prompts` |
| `xp_on`, `xp_*`, `xp_bg_*` | this one | Experience | switch, sliders | (window only) |
| `rest_*`, `regen_*`, `rage_loss`, `runic_loss` | this one | Rest and regeneration | sliders | (window only) |

### Settings versions

| Version | What changed |
|---|---|
| 1 | The window: every choice above |

Adding a choice (or changing what one does): give it `since` = the highest version in the table + 1, and add a line
here. Players see the window open by itself once, with that choice marked "New".

### Adding a choice from another module

Copy `src/TemucraftSettingsRegistry.h` (canonical here) into the module and register the choice once at startup
(from its `Add...Scripts` function, or its `OnAfterConfigLoad` when the range comes from the config):
`TemucraftRegisterChoice({ id, category, group, order, module, label / labelText, tip / tipText, type, options,
min, max, step, since, permission, shown, changeable, get, defaultValue, source, set, reset })`. `set` returns "" when
done or the reason to show. A module that registers still builds and works without this module.

### The protocol (addon prefix `TSET`, whispered to yourself)

- client -> server: `HELLO~<protocol>` (at login: the window is there, send the list), `LIST`, `SET~<id>~<value>`,
  `RESET~<id>`.
- server -> client: `BEGIN~<version>~<count>`, then per choice
  `C~<id>~<category>~<group>~<type>~<value>~<locked>~<since>~<min>~<max>~<step>~<source>~<has default>~<label>`
  (type 0 switch, 1 list, 2 number, 3 button; source character / account / server), `T~<id>~<tooltip>`,
  `O~<id>~<index>~<option>`, then `END~<version>`. After a change: `V~<id>~<value>~<source>~<locked>` and `OK~<id>`,
  or `ERR~<id>~<reason>`. `OPEN` opens the window, `DENIED` when the account lacks 103850.

## Install

1. Put the module in `modules/`, re-run CMake and build.
2. Apply `data/sql/db-characters`, `data/sql/db-world` and `data/sql/db-auth`.
3. `.temucraft settings` and `.temucraft graveyard` are for every player, on every realm and anywhere (no innkeeper
   needed): the auth SQL links them to the player roles 195 and 1010 (and the admin roles 192 and 1014). The old
   optional file `data/sql/optional/mod_temucraft_player_settings_rbac_players.sql` is no longer needed.
4. Copy `conf/mod-temucraft-player-settings.conf.dist` to `mod-temucraft-player-settings.conf` and restart.

## Ids

- Player gossip menu 1269900. RBAC 103850-103899 (103850 settings, 103851 graveyard). Spells 1269900-1269901. World table `mod_temucraft_arachnophobia`. Texts (module_string) 80-84 are Arachnophobia Mode, 90-99 the Temucraft Settings window (messages, "Save my choices for"), 100-116 the window's tooltips. Addon prefix `TSET`.

## Shared headers

`TemucraftPlayerSettings.h`, `TemucraftSettingsRegistry.h`, `TemucraftAddonMessage.h` and `TemucraftModuleText.h` in `src/` are shared with other Temucraft modules and must stay the same everywhere (all modules
share one include path). `_tools\check_shared_headers.py` checks the copies (`--fix` copies the canonical one over
them). This module holds the canonical `TemucraftPlayerSettings.h` and `TemucraftSettingsRegistry.h`; the canonical `TemucraftModuleText.h` is in mod-temucraft, `TemucraftAddonMessage.h` in mod-temucraft-client-version. Change the canonical copy, then run the check with `--fix`.
