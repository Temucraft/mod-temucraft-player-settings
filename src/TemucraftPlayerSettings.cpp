/*
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 */

// Player settings: every player picks his own rates and options in one window (.temucraft settings).
//
//   Experience       on or off; kill, quest, dungeon finder quest, exploration and pet rates (0 to 3);
//                    kill rates in each battleground (0 to 3).
//   Rest             rested experience growth in game, offline in an inn or city, offline outside, and the most
//                    rested experience you can store (between Blizzard's default and our recommended value).
//   Regeneration     health and mana regeneration, rage and runic power loss out of combat (default to recommended).
//   Reputation       reputation gain (0 to 2).
//   Spell pushback   server default, Vanilla/TBC, Wrath or Retail (no pushback). Read by mod-temucraft-classes.
//   Graveyard        a button that takes you to the nearest friendly or neutral graveyard (alive or dead; the
//                    server decides where and when it works: Temucraft.PlayerSettings.Graveyard.*).
//   World channel    join the cross-faction World channel at login.
//   Combat skills    level weapon skills, Defense and Unarmed by use (the normal game) or keep them at the maximum for
//                    the character's level. Professions, secondary skills, languages and riding are never touched.
//                    Server default and whether players may change it: Temucraft.PlayerSettings.CombatSkills.*.
//   Arachnophobia    see spiders as crabs, nerubians as makrura ... (TemucraftArachnophobia.cpp swaps the models in
//                    the packets sent to that player only). Temucraft.PlayerSettings.Arachnophobia.*.
//   Prompts          ask before a teleport or portal ("Teleport to: <where>" Accept/Cancel), ask before opening a
//                    chest, and a once-per-login chat line saying the prompts can be turned off. Stored on the player
//                    for mod-temucraft, which shows the prompts (TemucraftPlayerSettings.h). Server defaults and
//                    whether players may change them: Temucraft.PlayerSettings.TeleportConfirm.* / ChestConfirm.* /
//                    PromptReminder.*.
//
// A value can be saved for the whole account or only for this character. A character uses its own value, then the
// account's, then the server's (worldserver.conf). Every rate is relative to the server: a player who picks 2 while
// the server runs 1 gets twice the normal amount; with the server on 2, picking 1 halves it.

#include "Battleground.h"
#include "Channel.h"
#include "ChannelMgr.h"
#include "Chat.h"
#include "ChatCommand.h"
#include "Config.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "GameGraveyard.h"
#include "GameTime.h"
#include "GossipDef.h"
#include "Group.h"
#include "Map.h"
#include "Pet.h"
#include "Player.h"
#include "ReputationMgr.h"
#include "ScriptMgr.h"
#include "ScriptedGossip.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellMgr.h"
#include "StringConvert.h"
#include "TemucraftAddonMessage.h"
#include "TemucraftArachnophobia.h"
#include "TemucraftModuleText.h"
#include "TemucraftPlayerSettings.h"
#include "TemucraftSettingsRegistry.h"
#include "World.h"
#include "WorldSession.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <optional>
#include <unordered_map>

using namespace Acore::ChatCommands;

namespace
{
    char const* const MODULE = "mod-temucraft-player-settings";
    constexpr uint32 SETTINGS_MENU = 1269900;   // player gossip menu id (own number, not a gossip_menu row)

    enum Kind : uint8 { KIND_TOGGLE, KIND_NUMBER, KIND_CHOICE };

    enum SettingId : uint8
    {
        S_XP_ON, S_XP_KILL, S_XP_QUEST, S_XP_QUEST_DF, S_XP_EXPLORE, S_XP_PET,
        S_BG_AV, S_BG_WSG, S_BG_AB, S_BG_EOTS, S_BG_SOTA, S_BG_IC,
        S_REST_INGAME, S_REST_TAVERN, S_REST_WILD, S_REST_MAX,
        S_REGEN_HEALTH, S_REGEN_MANA, S_RAGE_LOSS, S_RUNIC_LOSS,
        S_REP_GAIN, S_PUSHBACK, S_WORLD_CHANNEL, S_COMBAT_MAX,
        S_PROMPT_TELEPORT, S_PROMPT_CHEST, S_PROMPT_REMIND,
        S_ARACHNOPHOBIA,
        S_OTHER_MOUNTS,
        S_COUNT
    };

    enum Page : uint8 { PAGE_MAIN, PAGE_XP, PAGE_BG, PAGE_REST, PAGE_REGEN };

    struct SettingInfo
    {
        char const* key;    // database name
        char const* name;
        Kind kind;
        Page page;
        uint32 textId;      // module_string id of the name
    };

    std::array<SettingInfo, S_COUNT> const SETTINGS =
    { {
        { "xp_on",         "Gain experience",                       KIND_TOGGLE, PAGE_XP,    20 },
        { "xp_kill",       "Kill experience",                       KIND_NUMBER, PAGE_XP,    21 },
        { "xp_quest",      "Quest experience",                      KIND_NUMBER, PAGE_XP,    22 },
        { "xp_quest_df",   "Dungeon finder quest experience",       KIND_NUMBER, PAGE_XP,    23 },
        { "xp_explore",    "Exploration experience",                KIND_NUMBER, PAGE_XP,    24 },
        { "xp_pet",        "Pet experience",                        KIND_NUMBER, PAGE_XP,    25 },
        { "xp_bg_av",      "Alterac Valley kills",                  KIND_NUMBER, PAGE_BG,    26 },
        { "xp_bg_wsg",     "Warsong Gulch kills",                   KIND_NUMBER, PAGE_BG,    27 },
        { "xp_bg_ab",      "Arathi Basin kills",                    KIND_NUMBER, PAGE_BG,    28 },
        { "xp_bg_eots",    "Eye of the Storm kills",                KIND_NUMBER, PAGE_BG,    29 },
        { "xp_bg_sota",    "Strand of the Ancients kills",          KIND_NUMBER, PAGE_BG,    30 },
        { "xp_bg_ic",      "Isle of Conquest kills",                KIND_NUMBER, PAGE_BG,    31 },
        { "rest_ingame",   "Rested experience in game",             KIND_NUMBER, PAGE_REST,  32 },
        { "rest_tavern",   "Rested experience offline, inn or city", KIND_NUMBER, PAGE_REST, 33 },
        { "rest_wild",     "Rested experience offline, outside",    KIND_NUMBER, PAGE_REST,  34 },
        { "rest_max",      "Most rested experience (levels)",       KIND_NUMBER, PAGE_REST,  35 },
        { "regen_health",  "Health regeneration",                   KIND_NUMBER, PAGE_REGEN, 36 },
        { "regen_mana",    "Mana regeneration",                     KIND_NUMBER, PAGE_REGEN, 37 },
        { "rage_loss",     "Rage loss out of combat",               KIND_NUMBER, PAGE_REGEN, 38 },
        { "runic_loss",    "Runic power loss out of combat",        KIND_NUMBER, PAGE_REGEN, 39 },
        { "rep_gain",      "Reputation gain",                       KIND_NUMBER, PAGE_MAIN,  40 },
        { "pushback",      "Spell pushback",                        KIND_CHOICE, PAGE_MAIN,  41 },
        { "world_channel", "Join the World channel at login",       KIND_TOGGLE, PAGE_MAIN,  43 },
        { "combat_max",    "Combat skills always at the maximum for my level", KIND_TOGGLE, PAGE_MAIN, 57 },
        { "prompt_teleport", "Ask before teleports and portals",   KIND_TOGGLE, PAGE_MAIN,  62 },
        { "prompt_chest",  "Ask before opening chests",             KIND_TOGGLE, PAGE_MAIN,  63 },
        { "prompt_remind", "Remind me that prompts can be turned off", KIND_TOGGLE, PAGE_MAIN, 64 },
        { "arachnophobia", "Arachnophobia Mode (spiders look like crabs)", KIND_TOGGLE, PAGE_MAIN, 80 },
        { "other_mounts",  "Ride the other faction's mounts I own", KIND_TOGGLE, PAGE_MAIN, 85 },
    } };

    std::array<char const*, 4> const PUSHBACK_NAMES = { "Server default", "Vanilla/TBC", "Wrath", "Retail (no pushback)" };

    struct Range
    {
        float min = 0.0f;
        float max = 3.0f;
        float blizzard = 1.0f;     // Blizzard's default, shown as a quick pick
        float recommended = 1.0f;  // our recommendation, shown as a quick pick
    };

    struct Config
    {
        bool enable = true;
        bool worldChannel = true;
        std::string worldChannelName = "World";
        uint32 regenHealthSpell = 1269900;
        uint32 regenPowerSpell = 1269901;
        bool graveyardAlive = true;      // the graveyard button works while alive
        bool graveyardDead = true;       // ... and while dead
        bool graveyardAnywhere = true;   // also in instances, battlegrounds and arenas (otherwise open world only)
        uint32 graveyardCooldown = 0;    // seconds between uses (0 = none)
        bool combatMaxDefault = false;   // combat skills always at the maximum for the level, for players who never picked
        bool combatMaxChoice = true;     // players may change it
        bool teleportConfirmDefault = true;   // ask before teleports and portals, for players who never picked
        bool teleportConfirmChoice = true;
        bool chestConfirmDefault = false;     // ask before opening chests
        bool chestConfirmChoice = true;
        bool promptReminderDefault = true;    // say once per login that the prompts can be turned off
        bool promptReminderChoice = true;
        bool arachnophobiaDefault = false;   // Arachnophobia Mode for players who never picked
        bool arachnophobiaChoice = true;     // players may change it
        bool otherMountsDefault = false;     // ride the other faction's mounts, for players who never picked
        bool otherMountsChoice = true;       // players may change it...
        bool otherMountsRestricted = true;   // ...offered only while mod-temucraft-account-wide refuses them
        uint32 dungeonKillBonus = 0;   // extra creature kill experience in 5-man dungeons, percent (0 = none)
        std::array<Range, S_COUNT> ranges;
    } cfg;

    // The server's own value for a setting (what a player gets when neither he nor his account picked one).
    float ServerValue(uint8 id)
    {
        switch (id)
        {
            case S_XP_ON:         return 1.0f;
            case S_XP_KILL:       return sWorld->getRate(RATE_XP_KILL);
            case S_XP_QUEST:      return sWorld->getRate(RATE_XP_QUEST);
            case S_XP_QUEST_DF:   return sWorld->getRate(RATE_XP_QUEST_DF);
            case S_XP_EXPLORE:    return sWorld->getRate(RATE_XP_EXPLORE);
            case S_XP_PET:        return sWorld->getRate(RATE_XP_PET);
            case S_BG_AV:         return sWorld->getRate(RATE_XP_BG_KILL_AV);
            case S_BG_WSG:        return sWorld->getRate(RATE_XP_BG_KILL_WSG);
            case S_BG_AB:         return sWorld->getRate(RATE_XP_BG_KILL_AB);
            case S_BG_EOTS:       return sWorld->getRate(RATE_XP_BG_KILL_EOTS);
            case S_BG_SOTA:       return sWorld->getRate(RATE_XP_BG_KILL_SOTA);
            case S_BG_IC:         return sWorld->getRate(RATE_XP_BG_KILL_IC);
            case S_REST_INGAME:   return sWorld->getRate(RATE_REST_INGAME);
            case S_REST_TAVERN:   return sWorld->getRate(RATE_REST_OFFLINE_IN_TAVERN_OR_CITY);
            case S_REST_WILD:     return sWorld->getRate(RATE_REST_OFFLINE_IN_WILDERNESS);
            case S_REST_MAX:      return sWorld->getRate(RATE_REST_MAX_BONUS);
            case S_REGEN_HEALTH:  return sWorld->getRate(RATE_HEALTH);
            case S_REGEN_MANA:    return sWorld->getRate(RATE_POWER_MANA);
            case S_RAGE_LOSS:     return sWorld->getRate(RATE_POWER_RAGE_LOSS);
            case S_RUNIC_LOSS:    return sWorld->getRate(RATE_POWER_RUNICPOWER_LOSS);
            case S_REP_GAIN:      return sWorld->getRate(RATE_REPUTATION_GAIN);
            case S_PUSHBACK:      return 0.0f;
            case S_WORLD_CHANNEL: return 1.0f;
            case S_COMBAT_MAX:    return cfg.combatMaxDefault ? 1.0f : 0.0f;
            case S_PROMPT_TELEPORT: return cfg.teleportConfirmDefault ? 1.0f : 0.0f;
            case S_PROMPT_CHEST:  return cfg.chestConfirmDefault ? 1.0f : 0.0f;
            case S_PROMPT_REMIND: return cfg.promptReminderDefault ? 1.0f : 0.0f;
            case S_ARACHNOPHOBIA: return cfg.arachnophobiaDefault ? 1.0f : 0.0f;
            case S_OTHER_MOUNTS:  return cfg.otherMountsDefault ? 1.0f : 0.0f;
            default:              return 0.0f;
        }
    }

    struct PlayerData
    {
        std::array<std::optional<float>, S_COUNT> character;
        std::array<std::optional<float>, S_COUNT> account;
        bool editAccount = true;       // where the window saves changes
        float lastRest = -1.0f;        // rest bonus at the last check
        uint32 restTimer = 0;
        uint32 petXpToRemove = 0;      // pet experience to take back (player picked a lower pet rate than the server)
        time_t graveyardUsed = 0;      // last use of the graveyard button
    };

    std::mutex sLock;
    std::unordered_map<uint32, PlayerData> sData;   // by character guid

    PlayerData* Data(Player const* player)
    {
        auto it = sData.find(player->GetGUID().GetCounter());
        return it == sData.end() ? nullptr : &it->second;
    }

    enum Source : uint8 { SOURCE_SERVER, SOURCE_ACCOUNT, SOURCE_CHARACTER };

    // Whether players may change this setting (otherwise everybody gets the server's value and the line is hidden).
    bool Offered(uint8 id)
    {
        if (id == S_ARACHNOPHOBIA)
            return cfg.arachnophobiaChoice;
        if (id == S_OTHER_MOUNTS)
            return cfg.otherMountsChoice && cfg.otherMountsRestricted;
        switch (id)
        {
            case S_COMBAT_MAX:      return cfg.combatMaxChoice;
            case S_PROMPT_TELEPORT: return cfg.teleportConfirmChoice;
            case S_PROMPT_CHEST:    return cfg.chestConfirmChoice;
            case S_PROMPT_REMIND:   return cfg.promptReminderChoice;
            default:                return true;
        }
    }

    float Value(Player const* player, uint8 id, Source* source = nullptr)
    {
        if (!Offered(id))
        {
            if (source) *source = SOURCE_SERVER;
            return ServerValue(id);
        }
        std::lock_guard lock(sLock);
        if (PlayerData const* data = Data(player))
        {
            if (data->character[id])
            {
                if (source) *source = SOURCE_CHARACTER;
                return *data->character[id];
            }
            if (data->account[id])
            {
                if (source) *source = SOURCE_ACCOUNT;
                return *data->account[id];
            }
        }
        if (source) *source = SOURCE_SERVER;
        return ServerValue(id);
    }

    // How much a player's pick changes the server amount: 1 = unchanged.
    float Ratio(Player const* player, uint8 id)
    {
        float server = ServerValue(id);
        if (server <= 0.0f)
            return 1.0f;   // nothing to scale from
        return Value(player, id) / server;
    }

    bool Toggle(Player const* player, uint8 id) { return Value(player, id) >= 0.5f; }

    std::string Format(float value)
    {
        std::string text = Acore::StringFormat("{:.2f}", value);
        while (text.size() > 1 && text.back() == '0')
            text.pop_back();
        if (text.back() == '.')
            text.pop_back();
        return text;
    }

    char const* Text(Player* player, uint32 id, char const* fallback) { return TemucraftModuleText(MODULE, player, id, fallback); }

    std::string SourceText(Player* player, Source source)
    {
        switch (source)
        {
            case SOURCE_CHARACTER: return Text(player, 3, "this character");
            case SOURCE_ACCOUNT:   return Text(player, 4, "account");
            default:               return Text(player, 5, "server");
        }
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Saving and loading

    void Save(Player* player, uint8 id, std::optional<float> value, bool account)
    {
        uint32 owner = account ? player->GetSession()->GetAccountId() : player->GetGUID().GetCounter();
        {
            std::lock_guard lock(sLock);
            PlayerData& data = sData[player->GetGUID().GetCounter()];
            (account ? data.account : data.character)[id] = value;
        }
        if (value)
            CharacterDatabase.Execute("REPLACE INTO `mod_temucraft_player_settings` (`scope`, `owner`, `setting`, `value`) VALUES ({}, {}, '{}', {})",
                account ? 0 : 1, owner, SETTINGS[id].key, *value);
        else
            CharacterDatabase.Execute("DELETE FROM `mod_temucraft_player_settings` WHERE `scope` = {} AND `owner` = {} AND `setting` = '{}'",
                account ? 0 : 1, owner, SETTINGS[id].key);
    }

    int8 IdByKey(std::string const& key)
    {
        for (uint8 i = 0; i < S_COUNT; ++i)
            if (key == SETTINGS[i].key)
                return int8(i);
        return -1;
    }

    float Clamp(uint8 id, float value)
    {
        switch (SETTINGS[id].kind)
        {
            case KIND_TOGGLE: return value >= 0.5f ? 1.0f : 0.0f;
            case KIND_CHOICE: return std::clamp(std::round(value), 0.0f, float(PUSHBACK_NAMES.size() - 1));
            default:          return std::clamp(value, cfg.ranges[id].min, cfg.ranges[id].max);
        }
    }

    void Load(Player* player)
    {
        PlayerData data;
        if (QueryResult result = CharacterDatabase.Query("SELECT `scope`, `setting`, `value` FROM `mod_temucraft_player_settings` WHERE (`scope` = 0 AND `owner` = {}) OR (`scope` = 1 AND `owner` = {})",
            player->GetSession()->GetAccountId(), player->GetGUID().GetCounter()))
        {
            do
            {
                Field* f = result->Fetch();
                int8 id = IdByKey(f[1].Get<std::string>());
                if (id < 0)
                    continue;
                float value = Clamp(uint8(id), f[2].Get<float>());   // the server may have narrowed a range since
                (f[0].Get<uint8>() == 0 ? data.account : data.character)[id] = value;
            } while (result->NextRow());
        }
        std::lock_guard lock(sLock);
        sData[player->GetGUID().GetCounter()] = data;
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Effects

    void ApplyPushback(Player* player)
    {
        // window choice: 0 server, 1 Vanilla/TBC, 2 Wrath, 3 Retail -> pushback modes -1 server, 2 classic, 1 Wrath, 0 off
        static constexpr std::array<int32, 4> MODES = { -1, 2, 1, 0 };
        uint32 choice = uint32(Value(player, S_PUSHBACK));
        TemucraftSetPlayerPushbackMode(player, MODES[std::min<uint32>(choice, 3)]);
    }

    // Combat skills: every weapon skill (Unarmed included) and Defense the character has goes to the maximum the
    // core gives it for his level (the skill's max). Only ever raises a value: switching back to "level by use" keeps
    // what he has. Professions, secondary skills, languages, riding and other skill lines are not touched.
    bool IsCombatSkill(SkillLineEntry const* skill)
    {
        if (!skill)
            return false;
        if (skill->id == SKILL_DEFENSE)
            return true;
        return skill->categoryId == SKILL_CATEGORY_WEAPON && !IsProfessionOrRidingSkill(skill->id);
    }

    void ApplyCombatSkills(Player* player)
    {
        if (!Toggle(player, S_COMBAT_MAX))
            return;
        bool defense = false;
        for (uint32 i = 0; i < sSkillLineStore.GetNumRows(); ++i)
        {
            SkillLineEntry const* skill = sSkillLineStore.LookupEntry(i);
            if (!IsCombatSkill(skill) || !player->HasSkill(skill->id))
                continue;
            uint16 max = player->GetPureMaxSkillValue(skill->id);
            uint16 value = player->GetPureSkillValue(skill->id);
            if (max <= 1 || value >= max)
                continue;   // max 1 = a skill without levels
            player->SetSkill(uint16(skill->id), player->GetSkillStep(uint16(skill->id)), max, max);
            if (skill->id == SKILL_DEFENSE)
                defense = true;
        }
        if (defense)
            player->UpdateDefenseBonusesMod();
    }

    // Prompts: mod-temucraft reads them from the player (TemucraftPlayerSettings.h).
    void ApplyPrompts(Player* player)
    {
        TemucraftSetPromptChoices(player, Toggle(player, S_PROMPT_TELEPORT), Toggle(player, S_PROMPT_CHEST), Toggle(player, S_PROMPT_REMIND));
    }

    // Regeneration and power loss through two hidden passive auras whose amounts are the player's change in percent.
    void SetAuraAmounts(Player* player, uint32 spellId, std::array<int32, 3> const& amounts)
    {
        bool needed = amounts[0] || amounts[1] || amounts[2];
        Aura* aura = player->GetAura(spellId);
        if (!needed)
        {
            if (aura)
                player->RemoveAurasDueToSpell(spellId);
            return;
        }
        if (!aura)
            aura = player->AddAura(spellId, player);
        if (!aura)
            return;   // spell row missing: the world SQL was not applied
        for (uint8 i = 0; i < 3; ++i)
            if (AuraEffect* effect = aura->GetEffect(i))
                effect->ChangeAmount(amounts[i]);
    }

    int32 Percent(Player const* player, uint8 id)
    {
        return int32(std::lround((Ratio(player, id) - 1.0f) * 100.0f));
    }

    void ApplyRegen(Player* player)
    {
        SetAuraAmounts(player, cfg.regenHealthSpell, { Percent(player, S_REGEN_HEALTH), Percent(player, S_REGEN_MANA), Percent(player, S_RAGE_LOSS) });
        SetAuraAmounts(player, cfg.regenPowerSpell, { Percent(player, S_RUNIC_LOSS), 0, 0 });
        player->UpdateManaRegen();
    }

    float RestCap(Player* player)
    {
        return float(player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP)) * Value(player, S_REST_MAX) / 2.0f;
    }

    void SetRest(Player* player, float value)
    {
        player->SetRestBonus(std::min(value, RestCap(player)));
        std::lock_guard lock(sLock);
        if (PlayerData* data = Data(player))
            data->lastRest = player->GetRestBonus();
    }

    // In game: the core adds rested experience at the server rate; the part over the player's rate is taken back.
    void UpdateRest(Player* player)
    {
        float last;
        {
            std::lock_guard lock(sLock);
            PlayerData* data = Data(player);
            if (!data)
                return;
            last = data->lastRest;
        }
        float now = player->GetRestBonus();
        float target = now;
        if (last >= 0.0f && now > last)
            target = last + (now - last) * Ratio(player, S_REST_INGAME);
        if (target > RestCap(player))
            target = RestCap(player);
        if (std::fabs(target - now) > 0.01f)
            SetRest(player, target);
        else
        {
            std::lock_guard lock(sLock);
            if (PlayerData* data = Data(player))
                data->lastRest = now;
        }
    }

    // Offline: the core added rested experience while loading the character; scale that part to the player's rate.
    void ApplyOfflineRest(Player* player)
    {
        float before = -1.0f;
        bool inn = false;
        if (QueryResult result = CharacterDatabase.Query("SELECT `rest_bonus`, `is_logout_resting` FROM `characters` WHERE `guid` = {}", player->GetGUID().GetCounter()))
        {
            before = result->Fetch()[0].Get<float>();
            inn = result->Fetch()[1].Get<uint8>() > 0;
        }
        float now = player->GetRestBonus();
        float target = now;
        if (before >= 0.0f && now > before)
            target = before + (now - before) * Ratio(player, inn ? S_REST_TAVERN : S_REST_WILD);
        SetRest(player, target);
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Graveyards: the nearest graveyard on this map that is linked to a zone for the player's faction or for both.

    std::unordered_map<uint32, uint8> sGraveyardTeams;   // graveyard id -> bit 1 Alliance, bit 2 Horde

    void LoadGraveyardTeams()
    {
        sGraveyardTeams.clear();
        if (QueryResult result = WorldDatabase.Query("SELECT `ID`, `Faction` FROM `graveyard_zone`"))
        {
            do
            {
                Field* f = result->Fetch();
                uint32 faction = f[1].Get<uint32>();
                uint8 bits = faction == ALLIANCE ? 1 : faction == HORDE ? 2 : 3;
                sGraveyardTeams[f[0].Get<uint32>()] |= bits;
            } while (result->NextRow());
        }
    }

    bool OpenWorld(Player* player)
    {
        Map* map = player->GetMap();
        return map && !map->Instanceable() && !player->InBattleground() && !player->InArena();
    }

    GraveyardStruct const* NearestGraveyard(Player* player, WorldLocation const& from)
    {
        uint8 bit = player->GetTeamId() == TEAM_ALLIANCE ? 1 : 2;
        GraveyardStruct const* best = nullptr;
        float bestDist = 0.0f;
        for (auto const& [id, graveyard] : sGraveyard->GetGraveyardData())
        {
            if (graveyard.Map != from.GetMapId())
                continue;
            auto team = sGraveyardTeams.find(id);
            if (team == sGraveyardTeams.end() || !(team->second & bit))
                continue;   // not linked to any zone for this faction: some are battleground or event graveyards
            float dist = from.GetExactDist2dSq(graveyard.x, graveyard.y);
            if (!best || dist < bestDist)
            {
                best = &graveyard;
                bestDist = dist;
            }
        }
        return best;
    }

    // ---------------------------------------------------------------------------------------------------------------
    // The window

    enum Sender : uint32
    {
        SENDER_PAGE = 1,     // action = page
        SENDER_SETTING,      // action = setting: open its page of quick picks
        SENDER_TOGGLE,       // action = setting
        SENDER_PICK,         // action = setting * 16 + pick
        SENDER_CLEAR,        // action = setting
        SENDER_SCOPE,
        SENDER_GRAVEYARD_NOW,
        SENDER_CODE,         // action = setting: typed value
        SENDER_CLOSE,
        SENDER_INFO
    };

    void Send(Player* player)
    {
        player->PlayerTalkClass->GetGossipMenu().SetMenuId(SETTINGS_MENU);
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
    }

    std::string ValueText(Player* player, uint8 id)
    {
        Source source;
        float value = Value(player, id, &source);
        std::string shown;
        switch (SETTINGS[id].kind)
        {
            case KIND_TOGGLE: shown = value >= 0.5f ? Text(player, 6, "on") : Text(player, 7, "off"); break;
            case KIND_CHOICE: shown = PUSHBACK_NAMES[std::min<uint32>(uint32(value), 3)]; break;
            default:          shown = Format(value); break;
        }
        return Acore::StringFormat("{}: |cff0070dd{}|r ({})", Text(player, SETTINGS[id].textId, SETTINGS[id].name), shown, SourceText(player, source));
    }

    void AddSettingLine(Player* player, uint8 id)
    {
        if (SETTINGS[id].kind == KIND_TOGGLE)
            AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1, ValueText(player, id), SENDER_TOGGLE, id);
        else
            AddGossipItemFor(player, GOSSIP_ICON_TRAINER, ValueText(player, id), SENDER_SETTING, id);
    }

    bool EditAccount(Player* player)
    {
        std::lock_guard lock(sLock);
        PlayerData* data = Data(player);
        return !data || data->editAccount;
    }

    void SendPage(Player* player, Page page)
    {
        ClearGossipMenuFor(player);
        bool account = EditAccount(player);
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, account
            ? Text(player, 8, "Changes are saved for: |cff0070ddthe whole account|r (click for this character only)")
            : Text(player, 9, "Changes are saved for: |cff0070ddthis character only|r (click for the whole account)"), SENDER_SCOPE, page);
        for (uint8 id = 0; id < S_COUNT; ++id)
            if (SETTINGS[id].page == page && Offered(id))
                AddSettingLine(player, id);
        if (page == PAGE_MAIN)
        {
            AddGossipItemFor(player, GOSSIP_ICON_TALK, Text(player, 10, "Experience rates"), SENDER_PAGE, PAGE_XP);
            AddGossipItemFor(player, GOSSIP_ICON_TALK, Text(player, 11, "Battleground kill experience"), SENDER_PAGE, PAGE_BG);
            AddGossipItemFor(player, GOSSIP_ICON_TALK, Text(player, 12, "Rested experience"), SENDER_PAGE, PAGE_REST);
            AddGossipItemFor(player, GOSSIP_ICON_TALK, Text(player, 13, "Regeneration"), SENDER_PAGE, PAGE_REGEN);
            if (cfg.graveyardAlive || cfg.graveyardDead)
                AddGossipItemFor(player, GOSSIP_ICON_TAXI, Text(player, 14, "Go to the nearest graveyard"), SENDER_GRAVEYARD_NOW, 0,
                    TemucraftTeleportBox(player, Text(player, 65, "the nearest graveyard")), 0, false);
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, Text(player, 15, "Close"), SENDER_CLOSE, 0);
        }
        else
            AddGossipItemFor(player, GOSSIP_ICON_TALK, Text(player, 16, "Back"), SENDER_PAGE, PAGE_MAIN);
        Send(player);
    }

    void SendSetting(Player* player, uint8 id)
    {
        ClearGossipMenuFor(player);
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, ValueText(player, id), SENDER_INFO, id);
        bool account = EditAccount(player);
        if (SETTINGS[id].kind == KIND_CHOICE)
        {
            for (uint8 pick = 0; pick < PUSHBACK_NAMES.size(); ++pick)
                AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1, PUSHBACK_NAMES[pick], SENDER_PICK, id * 16 + pick);
        }
        else
        {
            Range const& range = cfg.ranges[id];
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, Acore::StringFormat(Text(player, 17, "Range {} to {}. Server: {}."), Format(range.min), Format(range.max), Format(ServerValue(id))), SENDER_INFO, id);
            if (range.max > range.min)
                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG, Acore::StringFormat(Text(player, 18, "Type a value ({} to {})"), Format(range.min), Format(range.max)), SENDER_CODE, id, "", 0, true);
            // quick picks: 0 Blizzard default, 1 recommended, 2 lowest, 3 highest
            std::array<std::pair<char const*, float>, 4> const picks = { {
                { Text(player, 44, "Blizzard default"), range.blizzard },
                { Text(player, 45, "Recommended"), range.recommended },
                { Text(player, 46, "Lowest"), range.min },
                { Text(player, 47, "Highest"), range.max } } };
            std::array<float, 4> shown = { -1.0f, -1.0f, -1.0f, -1.0f };
            for (uint8 pick = 0; pick < picks.size(); ++pick)
            {
                float value = std::clamp(picks[pick].second, range.min, range.max);
                if (std::find(shown.begin(), shown.end(), value) != shown.end())
                    continue;   // same number as an earlier pick
                shown[pick] = value;
                AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1, Acore::StringFormat("{}: {}", picks[pick].first, Format(value)), SENDER_PICK, id * 16 + pick);
            }
        }
        AddGossipItemFor(player, GOSSIP_ICON_INTERACT_2, account
            ? Text(player, 19, "Remove the account's choice (use the server's)")
            : Text(player, 48, "Remove this character's choice (use the account's)"), SENDER_CLEAR, id);
        AddGossipItemFor(player, GOSSIP_ICON_TALK, Text(player, 16, "Back"), SENDER_PAGE, SETTINGS[id].page);
        Send(player);
    }

    void Changed(Player* player, uint8 id)
    {
        switch (id)
        {
            case S_PUSHBACK: ApplyPushback(player); break;
            case S_REGEN_HEALTH: case S_REGEN_MANA: case S_RAGE_LOSS: case S_RUNIC_LOSS: ApplyRegen(player); break;
            case S_REST_MAX: SetRest(player, player->GetRestBonus()); break;
            case S_COMBAT_MAX: ApplyCombatSkills(player); break;
            case S_PROMPT_TELEPORT: case S_PROMPT_CHEST: case S_PROMPT_REMIND: ApplyPrompts(player); break;
            case S_ARACHNOPHOBIA: TemucraftArachnophobiaSet(player, Toggle(player, S_ARACHNOPHOBIA)); break;
            case S_OTHER_MOUNTS: TemucraftSetPlayerAllowsOtherFactionMounts(player, Toggle(player, S_OTHER_MOUNTS)); break;
            default: break;
        }
    }

    void Set(Player* player, uint8 id, std::optional<float> value)
    {
        if (value)
            value = Clamp(id, *value);
        Save(player, id, value, EditAccount(player));
        Changed(player, id);
    }

    // Why the graveyard button can't be used right now, or nullptr when it can.
    char const* GraveyardBlocked(Player* player, uint32& wait)
    {
        wait = 0;
        bool alive = player->IsAlive();
        if (alive && !cfg.graveyardAlive)
            return Text(player, 52, "You can only do this while dead.");
        if (!alive && !cfg.graveyardDead)
            return Text(player, 53, "You can only do this while alive.");
        if (!cfg.graveyardAnywhere && !OpenWorld(player))
            return Text(player, 49, "You can't do this in instances, battlegrounds or arenas.");
        if (alive && player->IsInCombat())
            return Text(player, 54, "You can't do this in combat.");
        if (alive && (player->IsInFlight() || player->GetTransport()))
            return Text(player, 55, "You can't do this while flying or on a transport.");
        if (cfg.graveyardCooldown)
        {
            std::lock_guard lock(sLock);
            if (PlayerData* data = Data(player))
            {
                time_t ready = data->graveyardUsed + time_t(cfg.graveyardCooldown);
                time_t now = GameTime::GetGameTime().count();
                if (now < ready)
                {
                    wait = uint32(ready - now);
                    return Text(player, 56, "You can use this again in {} seconds.");
                }
            }
        }
        return nullptr;
    }

    void GoToNearestGraveyard(Player* player)
    {
        uint32 wait;
        if (char const* why = GraveyardBlocked(player, wait))
        {
            ChatHandler(player->GetSession()).SendSysMessage(wait ? Acore::StringFormat(why, wait) : std::string(why));
            return;
        }
        WorldLocation from = player->GetWorldLocation();
        if (!player->IsAlive() && !player->HasPlayerFlag(PLAYER_FLAGS_GHOST) && player->GetCorpseLocation().GetMapId() == player->GetMapId())
            from = player->GetCorpseLocation();
        // nearest on this map; instances usually have none, then the graveyard the core would use (outside the entrance)
        GraveyardStruct const* graveyard = NearestGraveyard(player, from);
        if (!graveyard)
            graveyard = sGraveyard->GetClosestGraveyard(player, player->GetTeamId());
        if (!graveyard)
        {
            ChatHandler(player->GetSession()).SendSysMessage(Text(player, 50, "There is no friendly or neutral graveyard near you."));
            return;
        }
        {
            std::lock_guard lock(sLock);
            if (PlayerData* data = Data(player))
                data->graveyardUsed = GameTime::GetGameTime().count();
        }
        if (!player->IsAlive() && !player->HasPlayerFlag(PLAYER_FLAGS_GHOST))
            player->BuildPlayerRepop();
        player->TeleportTo(graveyard->Map, graveyard->x, graveyard->y, graveyard->z, player->GetOrientation());
    }

    void JoinWorldChannel(Player* player)
    {
        if (!cfg.worldChannel || cfg.worldChannelName.empty() || !Toggle(player, S_WORLD_CHANNEL))
            return;
        if (ChannelMgr* mgr = ChannelMgr::forTeam(player->GetTeamId()))
            if (Channel* channel = mgr->GetJoinChannel(cfg.worldChannelName, 0))
                channel->JoinChannel(player, "");
    }

    uint8 BattlegroundSetting(uint32 mapId)
    {
        switch (mapId)
        {
            case 30:  return S_BG_AV;
            case 489: return S_BG_WSG;
            case 529: return S_BG_AB;
            case 566: return S_BG_EOTS;
            case 607: return S_BG_SOTA;
            case 628: return S_BG_IC;
            default:  return S_COUNT;
        }
    }
}

namespace
{
    // ---------------------------------------------------------------------------------------------------------------
    // The Temucraft Settings window (TemucraftSettings.lua in mod-temucraft-client-version): every choice of every
    // module (TemucraftSettingsRegistry.h), through addon messages with the prefix TSET (TemucraftAddonMessage.h).
    //   client -> server  HELLO~<protocol>    the window is there: remember it, send the list
    //                     LIST                send the list again
    //                     SET~<id>~<value>    change a choice (same checks as the text commands)
    //                     RESET~<id>          back to the default
    //   server -> client  BEGIN~<version>~<count>
    //                     C~<id>~<category>~<group>~<type>~<value>~<locked>~<since>~<min>~<max>~<step>~<source>~<has default>~<label>
    //                     T~<id>~<tooltip>    O~<id>~<index>~<option name>
    //                     END~<version>
    //                     V~<id>~<value>~<source>~<locked>   a choice's value after a change
    //                     OK~<id>  /  ERR~<id>~<reason>       the answer to SET / RESET
    //                     OPEN                open the window (.temucraft settings)
    //                     DENIED              the player may not use the settings (RBAC 103850)
    // <type>: 0 switch, 1 list, 2 number, 3 button. <version>: the highest `since` of the choices sent.
    char const* const WINDOW_PREFIX = "TSET";
    constexpr uint32 WINDOW_PROTOCOL = 1;
    constexpr uint32 PERMISSION_SETTINGS = 103850;
    constexpr uint32 PERMISSION_GRAVEYARD = 103851;

    struct TemucraftSettingsWindowClient : DataMap::Base
    {
        uint32 protocol = 0;
    };

    bool HasWindow(Player* player)
    {
        TemucraftSettingsWindowClient const* client = player->CustomData.Get<TemucraftSettingsWindowClient>("TemucraftSettingsWindow");
        return client && client->protocol > 0;
    }

    std::string ChoiceText(Player* player, TemucraftChoice const& c, uint32 id, std::string const& fallback)
    {
        if (c.module.empty() || !id)
            return fallback;
        return TemucraftModuleText(c.module, player, id, fallback.c_str());
    }

    bool Permitted(Player* player, TemucraftChoice const& c)
    {
        return !c.permission || player->GetSession()->HasPermission(c.permission);
    }

    bool Locked(Player* player, TemucraftChoice const& c)
    {
        return !c.set || !Permitted(player, c) || (c.changeable && !c.changeable(player));
    }

    bool Shown(Player* player, TemucraftChoice const& c)
    {
        return c.get && (!c.shown || c.shown(player));
    }

    TemucraftChoice const* FindChoice(std::string const& id)
    {
        for (TemucraftChoice const& c : TemucraftChoices())
            if (c.id == id)
                return &c;
        return nullptr;
    }

    std::string ChoiceSource(Player* player, TemucraftChoice const& c)
    {
        return c.source ? c.source(player) : "";
    }

    void SendWindow(Player* player, std::string const& text)
    {
        TemucraftAddonSend(player, WINDOW_PREFIX, text);
    }

    void SendValue(Player* player, TemucraftChoice const& c)
    {
        SendWindow(player, Acore::StringFormat("V~{}~{}~{}~{}", c.id, Format(c.get(player)), ChoiceSource(player, c), Locked(player, c) ? 1 : 0));
    }

    void SendChoiceList(Player* player)
    {
        if (!cfg.enable)
            return;
        if (!player->GetSession()->HasPermission(PERMISSION_SETTINGS))
        {
            SendWindow(player, "DENIED");
            return;
        }
        std::vector<TemucraftChoice const*> list;
        uint32 version = 0;
        for (TemucraftChoice const& c : TemucraftChoices())
            if (Shown(player, c))
            {
                list.push_back(&c);
                version = std::max(version, c.since);
            }
        // the window keeps this order inside a page (groups in the order of their first choice)
        std::stable_sort(list.begin(), list.end(), [](TemucraftChoice const* a, TemucraftChoice const* b) { return a->order < b->order; });
        SendWindow(player, Acore::StringFormat("BEGIN~{}~{}", version, list.size()));
        for (TemucraftChoice const* c : list)
        {
            SendWindow(player, Acore::StringFormat("C~{}~{}~{}~{}~{}~{}~{}~{}~{}~{}~{}~{}~{}", c->id, c->category,
                TemucraftAddonClean(ChoiceText(player, *c, c->groupText, c->group)), uint32(c->type), Format(c->get(player)),
                Locked(player, *c) ? 1 : 0, c->since, Format(c->min), Format(c->max), Format(c->step), ChoiceSource(player, *c),
                c->defaultValue || c->reset ? 1 : 0, TemucraftAddonClean(ChoiceText(player, *c, c->labelText, c->label))));
            if (!c->tip.empty())
                SendWindow(player, Acore::StringFormat("T~{}~{}", c->id, TemucraftAddonClean(ChoiceText(player, *c, c->tipText, c->tip))));
            for (std::size_t i = 0; i < c->options.size(); ++i)
                SendWindow(player, Acore::StringFormat("O~{}~{}~{}", c->id, i,
                    TemucraftAddonClean(ChoiceText(player, *c, c->options[i].textId, c->options[i].label))));
        }
        SendWindow(player, Acore::StringFormat("END~{}", version));
    }

    // The same checks as the text commands: settings on, RBAC, the server lets players choose, the value fits.
    std::string CheckChange(Player* player, TemucraftChoice const& c)
    {
        if (!cfg.enable)
            return Text(player, 1, "Player settings are off on this server.");
        if (!Permitted(player, c))
            return Text(player, 90, "You may not change this one.");
        if (Locked(player, c))
            return Text(player, 67, "The server decides this one.");
        return "";
    }

    std::string ChangeChoice(Player* player, TemucraftChoice const& c, std::string const& text)
    {
        std::string why = CheckChange(player, c);
        if (!why.empty())
            return why;
        std::string number = text;
        std::replace(number.begin(), number.end(), ',', '.');
        Optional<float> value = Acore::StringTo<float>(number);
        if (!value || !std::isfinite(*value))
            return Text(player, 51, "Please type a number, for example 1.5");
        float v = *value;
        switch (c.type)
        {
            case TemucraftChoiceType::Bool:
                v = v >= 0.5f ? 1.0f : 0.0f;
                break;
            case TemucraftChoiceType::Enum:
                v = std::round(v);
                if (v < 0.0f || v >= float(c.options.size()))
                    return Text(player, 91, "That is not one of the choices.");
                break;
            case TemucraftChoiceType::Number:
                if (v < c.min - 0.0001f || v > c.max + 0.0001f)
                    return Acore::StringFormat(Text(player, 92, "Pick a value from {} to {}."), Format(c.min), Format(c.max));
                v = std::clamp(v, c.min, c.max);
                break;
            case TemucraftChoiceType::Action:
                v = 1.0f;
                break;
        }
        return c.set(player, v);
    }

    std::string ResetChoice(Player* player, TemucraftChoice const& c)
    {
        std::string why = CheckChange(player, c);
        if (!why.empty())
            return why;
        if (c.reset)
            return c.reset(player);
        if (c.defaultValue)
            return c.set(player, c.defaultValue(player));
        return Text(player, 93, "This one has no default.");
    }

    void HandleWindowMessage(Player* player, std::string const& body)
    {
        std::vector<std::string> a = TemucraftAddonFields(body);
        if (a.empty())
            return;
        if (a[0] == "HELLO")
        {
            uint32 protocol = a.size() > 1 ? Acore::StringTo<uint32>(a[1]).value_or(1) : 1;
            player->CustomData.GetDefault<TemucraftSettingsWindowClient>("TemucraftSettingsWindow")->protocol = std::max<uint32>(protocol, 1);
            SendChoiceList(player);
            return;
        }
        if (a[0] == "LIST")
        {
            SendChoiceList(player);
            return;
        }
        if ((a[0] != "SET" || a.size() < 3) && (a[0] != "RESET" || a.size() < 2))
            return;
        TemucraftChoice const* c = FindChoice(a[1]);
        if (!c || !Shown(player, *c))
        {
            SendWindow(player, Acore::StringFormat("ERR~{}~{}", a[1], Text(player, 94, "This choice is not on this server.")));
            return;
        }
        std::string why = a[0] == "SET" ? ChangeChoice(player, *c, a[2]) : ResetChoice(player, *c);
        if (!why.empty())
        {
            SendWindow(player, Acore::StringFormat("ERR~{}~{}", c->id, TemucraftAddonClean(why)));
            SendValue(player, *c);
            return;
        }
        if (c->id == "save_for")
            SendChoiceList(player);   // every value's source can change
        else
            SendValue(player, *c);
        SendWindow(player, "OK~" + c->id);
    }

    // ---------------------------------------------------------------------------------------------------------------
    // This module's own choices in the window (registered again on every config load: ranges and switches change).

    struct NativeChoice
    {
        char const* category;
        char const* group;
        uint32 groupText;
        uint32 order;
        float step;
        uint32 tipText;
        char const* tip;
    };

    std::array<NativeChoice, S_COUNT> const NATIVE =
    { {
        { "experience", "", 0, 10, 1.0f, 100, "Off: no experience at all; quests give money instead, as at the top level." },
        { "experience", "", 0, 11, 0.05f, 101, "Relative to the server: 2 doubles the normal amount, 0.5 halves it." },
        { "experience", "", 0, 12, 0.05f, 101, "Relative to the server: 2 doubles the normal amount, 0.5 halves it." },
        { "experience", "", 0, 13, 0.05f, 101, "Relative to the server: 2 doubles the normal amount, 0.5 halves it." },
        { "experience", "", 0, 14, 0.05f, 101, "Relative to the server: 2 doubles the normal amount, 0.5 halves it." },
        { "experience", "", 0, 15, 0.05f, 102, "Experience your hunter pet gets, relative to the server." },
        { "experience", "Battleground kills", 11, 20, 0.05f, 103, "Experience for kills in this battleground, relative to the server." },
        { "experience", "Battleground kills", 11, 21, 0.05f, 103, "Experience for kills in this battleground, relative to the server." },
        { "experience", "Battleground kills", 11, 22, 0.05f, 103, "Experience for kills in this battleground, relative to the server." },
        { "experience", "Battleground kills", 11, 23, 0.05f, 103, "Experience for kills in this battleground, relative to the server." },
        { "experience", "Battleground kills", 11, 24, 0.05f, 103, "Experience for kills in this battleground, relative to the server." },
        { "experience", "Battleground kills", 11, 25, 0.05f, 103, "Experience for kills in this battleground, relative to the server." },
        { "rest", "Rested experience", 12, 10, 0.05f, 104, "How fast rested experience grows, between Blizzard's default and our recommended value." },
        { "rest", "Rested experience", 12, 11, 0.05f, 104, "How fast rested experience grows, between Blizzard's default and our recommended value." },
        { "rest", "Rested experience", 12, 12, 0.05f, 104, "How fast rested experience grows, between Blizzard's default and our recommended value." },
        { "rest", "Rested experience", 12, 13, 0.05f, 105, "The most rested experience you can store, in levels." },
        { "rest", "Regeneration", 13, 20, 0.05f, 106, "Out of combat regeneration, between Blizzard's default and our recommended value." },
        { "rest", "Regeneration", 13, 21, 0.05f, 106, "Out of combat regeneration, between Blizzard's default and our recommended value." },
        { "rest", "Regeneration", 13, 22, 0.05f, 107, "How fast rage drains out of combat (lower keeps it longer)." },
        { "rest", "Regeneration", 13, 23, 0.05f, 107, "How fast runic power drains out of combat (lower keeps it longer)." },
        { "gameplay", "", 0, 20, 0.05f, 108, "Reputation you gain, relative to the server. Losses stay the same." },
        { "combat", "", 0, 20, 1.0f, 109, "How much taking damage pushes back your casts." },
        { "gameplay", "", 0, 21, 1.0f, 110, "Join the cross-faction World channel when you log in." },
        { "combat", "", 0, 10, 1.0f, 111, "Weapon skills, Unarmed and Defense. Off: they go up as you use them. On: always at the maximum for your level." },
        { "prompts", "", 0, 10, 1.0f, 112, "\"Teleport to: <where>\" with Accept and Cancel before gossip teleports, city, dungeon and mage portals." },
        { "prompts", "", 0, 11, 1.0f, 113, "\"Open: <chest>\" with Accept and Cancel before a chest is opened." },
        { "prompts", "", 0, 12, 1.0f, 114, "One chat line per login, at the first prompt, saying they can be turned off." },
        { "accessibility", "", 0, 10, 1.0f, 115, "Spiders look like crabs, nerubians like makrura, only for you. It doesn't change the game or its difficulty." },
        { "gameplay", "", 0, 22, 1.0f, 116, "Mounts only the other faction may ride are refused on this server. On: you can still ride the ones you own." },
    } };

    float NativeDefault(uint8 id)
    {
        return ServerValue(id);
    }

    void RegisterNativeChoices()
    {
        for (uint8 id = 0; id < S_COUNT; ++id)
        {
            NativeChoice const& n = NATIVE[id];
            TemucraftChoice c;
            c.id = SETTINGS[id].key;
            c.category = n.category;
            c.group = n.group;
            c.groupText = n.groupText;
            c.order = n.order;
            c.module = MODULE;
            c.labelText = SETTINGS[id].textId;
            c.label = SETTINGS[id].name;
            c.tipText = n.tipText;
            c.tip = n.tip;
            c.since = 1;
            c.permission = PERMISSION_SETTINGS;
            switch (SETTINGS[id].kind)
            {
                case KIND_TOGGLE: c.type = TemucraftChoiceType::Bool; break;
                case KIND_CHOICE:
                    c.type = TemucraftChoiceType::Enum;
                    for (char const* name : PUSHBACK_NAMES)
                        c.options.push_back({ 0, name });
                    c.max = float(PUSHBACK_NAMES.size() - 1);
                    break;
                default:
                    c.type = TemucraftChoiceType::Number;
                    c.min = cfg.ranges[id].min;
                    c.max = cfg.ranges[id].max;
                    c.step = n.step;
                    break;
            }
            if (id == S_OTHER_MOUNTS)
                c.shown = [](Player*) { return cfg.otherMountsRestricted; };   // nothing to choose while every mount works
            else if (id == S_ARACHNOPHOBIA)
                c.shown = [](Player*) { return TemucraftArachnophobiaDisplayCount() > 0; };
            c.changeable = [id](Player*) { return Offered(id); };
            c.get = [id](Player* player) { return Value(player, id); };
            c.defaultValue = [id](Player*) { return NativeDefault(id); };
            c.source = [id](Player* player)
            {
                if (!Offered(id))
                    return std::string("server");
                Source source;
                Value(player, id, &source);
                return std::string(source == SOURCE_CHARACTER ? "character" : source == SOURCE_ACCOUNT ? "account" : "server");
            };
            c.set = [id](Player* player, float value) { Set(player, id, value); return std::string(); };
            c.reset = [id](Player* player) { Set(player, id, std::nullopt); return std::string(); };
            TemucraftRegisterChoice(std::move(c));
        }

        // where the choices above are saved (only for this module's choices: the others say where they keep theirs)
        TemucraftChoice scope;
        scope.id = "save_for";
        scope.category = "gameplay";
        scope.order = 0;
        scope.module = MODULE;
        scope.labelText = 95;
        scope.label = "Save my choices for";
        scope.tipText = 96;
        scope.tip = "The whole account, or only this character. A character uses its own choice, then the account's, then the server's.";
        scope.type = TemucraftChoiceType::Enum;
        scope.options = { { 97, "The whole account" }, { 98, "This character only" } };
        scope.max = 1.0f;
        scope.permission = PERMISSION_SETTINGS;
        scope.get = [](Player* player) { return EditAccount(player) ? 0.0f : 1.0f; };
        scope.set = [](Player* player, float value)
        {
            std::lock_guard lock(sLock);
            sData[player->GetGUID().GetCounter()].editAccount = value < 0.5f;
            return std::string();
        };
        TemucraftRegisterChoice(std::move(scope));

        // the graveyard button
        TemucraftChoice graveyard;
        graveyard.id = "graveyard";
        graveyard.category = "gameplay";
        graveyard.order = 90;
        graveyard.module = MODULE;
        graveyard.labelText = 14;
        graveyard.label = "Go to the nearest graveyard";
        graveyard.tipText = 99;
        graveyard.tip = "Takes you to the nearest friendly or neutral graveyard (also .temucraft graveyard).";
        graveyard.type = TemucraftChoiceType::Action;
        graveyard.permission = PERMISSION_GRAVEYARD;
        graveyard.shown = [](Player*) { return cfg.graveyardAlive || cfg.graveyardDead; };
        graveyard.get = [](Player*) { return 0.0f; };
        graveyard.set = [](Player* player, float)
        {
            uint32 wait;
            if (char const* why = GraveyardBlocked(player, wait))
                return wait ? Acore::StringFormat(why, wait) : std::string(why);
            GoToNearestGraveyard(player);
            return std::string();
        };
        TemucraftRegisterChoice(std::move(graveyard));
    }
}

class TemucraftPlayerSettings_Window : public PlayerScript
{
public:
    TemucraftPlayerSettings_Window() : PlayerScript("TemucraftPlayerSettings_Window", { PLAYERHOOK_CAN_PLAYER_USE_PRIVATE_CHAT }) { }

    using PlayerScript::OnPlayerCanUseChat;
    bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 language, std::string& msg, Player* receiver) override
    {
        std::string body;
        if (!TemucraftAddonParse(player, type, language, msg, receiver, WINDOW_PREFIX, body))
            return true;
        HandleWindowMessage(player, body);
        return false;
    }
};

class TemucraftPlayerSettings_Player : public PlayerScript
{
public:
    TemucraftPlayerSettings_Player() : PlayerScript("TemucraftPlayerSettings_Player", {
        PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT, PLAYERHOOK_ON_UPDATE, PLAYERHOOK_ON_GIVE_EXP,
        PLAYERHOOK_ON_REPUTATION_CHANGE, PLAYERHOOK_ON_GOSSIP_SELECT, PLAYERHOOK_ON_GOSSIP_SELECT_CODE,
        PLAYERHOOK_SHOULD_BE_REWARDED_WITH_MONEY_INSTEAD_OF_EXP,
        PLAYERHOOK_ON_LEVEL_CHANGED, PLAYERHOOK_ON_LEARN_SPELL }) { }

    void OnPlayerLogin(Player* player) override
    {
        if (!cfg.enable)
            return;
        Load(player);
        ApplyPushback(player);
        ApplyRegen(player);
        ApplyOfflineRest(player);
        JoinWorldChannel(player);
        TemucraftArachnophobiaSet(player, Toggle(player, S_ARACHNOPHOBIA));
        TemucraftSetPlayerAllowsOtherFactionMounts(player, Toggle(player, S_OTHER_MOUNTS));
        ApplyCombatSkills(player);
        ApplyPrompts(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        std::lock_guard lock(sLock);
        sData.erase(player->GetGUID().GetCounter());
    }

    void OnPlayerLevelChanged(Player* player, uint8 /*oldLevel*/) override
    {
        if (!cfg.enable)
            return;
        {
            std::lock_guard lock(sLock);
            if (PlayerData* data = Data(player))
                data->lastRest = player->GetRestBonus();
        }
        ApplyCombatSkills(player);
    }

    // A new weapon skill (trainer, Defense at level 10 ...) starts at 1: raise it at once.
    void OnPlayerLearnSpell(Player* player, uint32 spellId) override
    {
        if (!cfg.enable || player->GetSession()->PlayerLoading())
            return;   // while loading, the login does it
        if (sSpellMgr->GetSpellLearnSkill(spellId))   // a spell that gives a skill line (weapon, Defense ...)
            ApplyCombatSkills(player);
    }

    void OnPlayerUpdate(Player* player, uint32 diff) override
    {
        if (!cfg.enable)
            return;
        uint32 petTake = 0;
        {
            std::lock_guard lock(sLock);
            PlayerData* data = Data(player);
            if (!data)
                return;
            data->restTimer += diff;
            if (data->restTimer < 1000)
                return;
            data->restTimer = 0;
            std::swap(petTake, data->petXpToRemove);
        }
        UpdateRest(player);
        if (petTake)
            if (Pet* pet = player->GetPet())
            {
                uint32 xp = pet->GetUInt32Value(UNIT_FIELD_PETEXPERIENCE);
                pet->SetUInt32Value(UNIT_FIELD_PETEXPERIENCE, xp > petTake ? xp - petTake : 0);
            }
    }

    void OnPlayerGiveXP(Player* player, uint32& amount, Unit* /*victim*/, uint8 xpSource) override
    {
        // Dungeon kills (5-man dungeons only: not raids, battlegrounds or the open world) give more experience, for
        // players and bots alike (bots are players). Before the player's own rate, which still applies on top.
        if (cfg.dungeonKillBonus && xpSource == XPSOURCE_KILL && amount && player->GetMap() && player->GetMap()->IsNonRaidDungeon())
            amount += uint32(std::lround(amount * (cfg.dungeonKillBonus / 100.0)));

        if (!cfg.enable || !amount)
            return;
        if (!Toggle(player, S_XP_ON))
        {
            amount = 0;
            return;
        }
        uint8 id = S_COUNT;
        switch (xpSource)
        {
            case XPSOURCE_KILL:
                id = player->InBattleground() ? BattlegroundSetting(player->GetMapId()) : S_XP_KILL;
                break;
            case XPSOURCE_QUEST:    id = S_XP_QUEST; break;
            case XPSOURCE_QUEST_DF: id = S_XP_QUEST_DF; break;
            case XPSOURCE_EXPLORE:  id = S_XP_EXPLORE; break;
            default: break;
        }
        if (id != S_COUNT)
            amount = uint32(std::lround(amount * Ratio(player, id)));

        // The core gives a hunter pet a share of the player's kill experience times Rate.XP.Pet right after this hook.
        if (xpSource == XPSOURCE_KILL && amount)
        {
            Pet* pet = player->GetPet();
            float server = ServerValue(S_XP_PET);
            if (pet && pet->getPetType() == HUNTER_PET && server > 0.0f)
            {
                float share = player->GetGroup() ? amount / 2.0f : float(amount);
                float wanted = share * Value(player, S_XP_PET);
                float given = share * server;
                if (wanted > given)
                    pet->GivePetXP(uint32((wanted - given) / server));
                else if (wanted < given)
                {
                    std::lock_guard lock(sLock);
                    if (PlayerData* data = Data(player))
                        data->petXpToRemove += uint32(given - wanted);
                }
            }
        }
    }

    bool OnPlayerShouldBeRewardedWithMoneyInsteadOfExp(Player* player) override
    {
        return cfg.enable && !Toggle(player, S_XP_ON);
    }

    bool OnPlayerReputationChange(Player* player, uint32 factionID, int32& standing, bool incremental) override
    {
        if (!cfg.enable || !incremental)
            return true;
        int32 old = player->GetReputationMgr().GetReputation(factionID);
        int32 gain = standing - old;
        if (gain <= 0)
            return true;   // losses stay as they are
        float ratio = Ratio(player, S_REP_GAIN);
        if (ratio != 1.0f)
            standing = std::min<int32>(old + int32(std::lround(gain * ratio)), ReputationMgr::Reputation_Cap);
        return true;
    }

    void OnPlayerGossipSelect(Player* player, uint32 menuId, uint32 sender, uint32 action) override
    {
        if (menuId != SETTINGS_MENU || !cfg.enable)
            return;
        switch (sender)
        {
            case SENDER_PAGE:
                SendPage(player, Page(std::min<uint32>(action, PAGE_REGEN)));
                return;
            case SENDER_SETTING:
                if (action < S_COUNT && Offered(uint8(action)))
                    SendSetting(player, uint8(action));
                return;
            case SENDER_TOGGLE:
                if (action < S_COUNT && Offered(uint8(action)))
                {
                    Set(player, uint8(action), Toggle(player, uint8(action)) ? 0.0f : 1.0f);
                    SendPage(player, SETTINGS[action].page);
                }
                return;
            case SENDER_PICK:
            {
                uint8 id = uint8(action / 16), pick = uint8(action % 16);
                if (id >= S_COUNT)
                    return;
                if (SETTINGS[id].kind == KIND_CHOICE)
                    Set(player, id, float(pick));
                else
                {
                    Range const& range = cfg.ranges[id];
                    std::array<float, 4> const values = { range.blizzard, range.recommended, range.min, range.max };
                    Set(player, id, values[std::min<uint8>(pick, 3)]);
                }
                SendSetting(player, id);
                return;
            }
            case SENDER_CLEAR:
                if (action < S_COUNT && Offered(uint8(action)))
                {
                    Set(player, uint8(action), std::nullopt);
                    SendSetting(player, uint8(action));
                }
                return;
            case SENDER_SCOPE:
            {
                {
                    std::lock_guard lock(sLock);
                    if (PlayerData* data = Data(player))
                        data->editAccount = !data->editAccount;
                }
                SendPage(player, Page(std::min<uint32>(action, PAGE_REGEN)));
                return;
            }
            case SENDER_GRAVEYARD_NOW:
                CloseGossipMenuFor(player);
                GoToNearestGraveyard(player);
                return;
            case SENDER_INFO:
                if (action < S_COUNT)
                    SendSetting(player, uint8(action));
                return;
            default:
                CloseGossipMenuFor(player);
                return;
        }
    }

    void OnPlayerGossipSelectCode(Player* player, uint32 menuId, uint32 sender, uint32 action, char const* code) override
    {
        if (menuId != SETTINGS_MENU || !cfg.enable || sender != SENDER_CODE || action >= S_COUNT || !code)
            return;
        std::string text = code;
        std::replace(text.begin(), text.end(), ',', '.');
        Optional<float> value = Acore::StringTo<float>(text);
        if (!value || !std::isfinite(*value))
            ChatHandler(player->GetSession()).SendSysMessage(Text(player, 51, "Please type a number, for example 1.5"));
        else
            Set(player, uint8(action), *value);
        SendSetting(player, uint8(action));
    }
};

class TemucraftPlayerSettings_Command : public CommandScript
{
public:
    TemucraftPlayerSettings_Command() : CommandScript("TemucraftPlayerSettings_Command") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable commandTable =
        {
            { "temucraft settings", HandleSettings, 103850, Console::No },
            { "temucraft settings menu", HandleMenu, 103850, Console::No },
            { "temucraft settings combatskills", HandleCombatSkills, 103850, Console::No },
            { "temucraft settings arachnophobia", HandleArachnophobia, 103850, Console::No },
            { "temucraft settings prompts", HandlePrompts, 103850, Console::No },
            { "temucraft settings othermounts", HandleOtherMounts, 103850, Console::No },
            { "temucraft graveyard", HandleGraveyard, 103851, Console::No },
        };
        return commandTable;
    }

    static bool HandleSettings(ChatHandler* handler)
    {
        if (!cfg.enable)
        {
            handler->SendSysMessage(TemucraftModuleText(MODULE, handler, 1, "Player settings are off on this server."));
            return true;
        }
        Player* player = handler->GetSession()->GetPlayer();
        if (HasWindow(player))
        {
            // the client has the Temucraft Settings window: open it (".temucraft settings menu" is the old one)
            SendChoiceList(player);
            SendWindow(player, "OPEN");
            return true;
        }
        SendPage(player, PAGE_MAIN);
        return true;
    }

    // .temucraft settings menu: the settings as a gossip window (the text version), also with the new client
    static bool HandleMenu(ChatHandler* handler)
    {
        if (!cfg.enable)
        {
            handler->SendSysMessage(TemucraftModuleText(MODULE, handler, 1, "Player settings are off on this server."));
            return true;
        }
        SendPage(handler->GetSession()->GetPlayer(), PAGE_MAIN);
        return true;
    }

    // .temucraft settings combatskills [max | use]: without a word, says what it does and opens the window.
    // .temucraft settings othermounts [on | off]: keep riding the other faction's mounts you own
    static bool HandleOtherMounts(ChatHandler* handler, Optional<std::string> choice)
    {
        Player* player = handler->GetSession()->GetPlayer();
        if (!cfg.enable)
        {
            handler->SendSysMessage(TemucraftModuleText(MODULE, handler, 1, "Player settings are off on this server."));
            return true;
        }
        if (!Offered(S_OTHER_MOUNTS))
        {
            handler->SendSysMessage(!cfg.otherMountsRestricted
                ? Text(player, 86, "On this server every mount you own can be ridden.")
                : Text(player, 87, "On this server mounts of the other faction can't be ridden."));
            return true;
        }
        if (choice)
        {
            std::string word = *choice;
            std::transform(word.begin(), word.end(), word.begin(), ::tolower);
            if (word == "on" || word == "1")
                Set(player, S_OTHER_MOUNTS, 1.0f);
            else if (word == "off" || word == "0")
                Set(player, S_OTHER_MOUNTS, 0.0f);
            else
            {
                handler->SendSysMessage(Text(player, 88, "Type on or off."));
                return true;
            }
        }
        handler->SendSysMessage(Text(player, 89, "Mounts only the other faction may ride (its racial and faction vendor mounts) are refused on this server. On: you can still ride the ones you own. Neutral mounts always work."));
        handler->SendSysMessage(ValueText(player, S_OTHER_MOUNTS));
        return true;
    }

    static bool HandleCombatSkills(ChatHandler* handler, Optional<std::string> choice)
    {
        Player* player = handler->GetSession()->GetPlayer();
        if (!cfg.enable)
        {
            handler->SendSysMessage(TemucraftModuleText(MODULE, handler, 1, "Player settings are off on this server."));
            return true;
        }
        if (!cfg.combatMaxChoice)
        {
            handler->SendSysMessage(Toggle(player, S_COMBAT_MAX)
                ? Text(player, 58, "On this server your combat skills are always at the maximum for your level.")
                : Text(player, 59, "On this server your combat skills go up as you use them."));
            return true;
        }
        if (choice)
        {
            std::string word = *choice;
            std::transform(word.begin(), word.end(), word.begin(), ::tolower);
            if (word == "max" || word == "on" || word == "1")
                Set(player, S_COMBAT_MAX, 1.0f);
            else if (word == "use" || word == "off" || word == "0")
                Set(player, S_COMBAT_MAX, 0.0f);
            else
            {
                handler->SendSysMessage(Text(player, 60, "Type max (always at the maximum for your level) or use (level them by using them)."));
                return true;
            }
        }
        handler->SendSysMessage(Text(player, 61, "Combat skills are your weapon skills, Unarmed and Defense. Off: they go up as you use them (the normal game). On: they are always at the maximum for your level. Professions are never changed. Turning it off keeps what you have."));
        handler->SendSysMessage(ValueText(player, S_COMBAT_MAX));
        if (!choice)
            SendPage(player, PAGE_MAIN);
        return true;
    }

    // .temucraft settings prompts [teleports | chests | reminder] [on | off]: without words, says what they do, shows
    // the three values and opens the window.
    static bool HandlePrompts(ChatHandler* handler, Optional<std::string> which, Optional<std::string> onOff)
    {
        Player* player = handler->GetSession()->GetPlayer();
        if (!cfg.enable)
        {
            handler->SendSysMessage(TemucraftModuleText(MODULE, handler, 1, "Player settings are off on this server."));
            return true;
        }
        if (which)
        {
            std::string word = *which;
            std::transform(word.begin(), word.end(), word.begin(), ::tolower);
            uint8 id = S_COUNT;
            if (word == "teleports" || word == "teleport" || word == "portals" || word == "portal")
                id = S_PROMPT_TELEPORT;
            else if (word == "chests" || word == "chest")
                id = S_PROMPT_CHEST;
            else if (word == "reminder" || word == "remind")
                id = S_PROMPT_REMIND;
            std::string value = onOff ? *onOff : "";
            std::transform(value.begin(), value.end(), value.begin(), ::tolower);
            bool on = value == "on" || value == "1", off = value == "off" || value == "0";
            if (id == S_COUNT || (!on && !off))
            {
                handler->SendSysMessage(Text(player, 66, "Type teleports, chests or reminder, then on or off. Example: .temucraft settings prompts teleports off"));
                return true;
            }
            if (!Offered(id))
            {
                handler->SendSysMessage(Text(player, 67, "The server decides this one."));
                handler->SendSysMessage(ValueText(player, id));
                return true;
            }
            Set(player, id, on ? 1.0f : 0.0f);
            handler->SendSysMessage(ValueText(player, id));
            return true;
        }
        handler->SendSysMessage(Text(player, 68, "Prompts: before a teleport or portal (gossip lines, city and dungeon portals, mage portals) you get \"Teleport to: <where>\" with Accept and Cancel; chests can ask \"Open: <chest>\" too. Turned off, they work at once."));
        handler->SendSysMessage(ValueText(player, S_PROMPT_TELEPORT));
        handler->SendSysMessage(ValueText(player, S_PROMPT_CHEST));
        handler->SendSysMessage(ValueText(player, S_PROMPT_REMIND));
        SendPage(player, PAGE_MAIN);
        return true;
    }

    // Always plain English "Arachnophobia Mode: on" / "off" (never translated): the client's Options window reads this
    // line to know the server has the setting and what it is.
    static std::string ArachnophobiaStatus(Player* player)
    {
        Source source;
        bool on = Value(player, S_ARACHNOPHOBIA, &source) >= 0.5f;
        return Acore::StringFormat("Arachnophobia Mode: {} ({})", on ? "on" : "off", SourceText(player, source));
    }

    // .temucraft settings arachnophobia [on | off]: without a word, says what it does and shows the value. The client's
    // Options window (Accessibility > General > Arachnophobia Mode) sends it with on or off (whispered to the player
    // himself: commands are read before a whisper is sent) and without a word to ask for the value.
    static bool HandleArachnophobia(ChatHandler* handler, Optional<std::string> choice)
    {
        Player* player = handler->GetSession()->GetPlayer();
        if (!cfg.enable)
        {
            handler->SendSysMessage(TemucraftModuleText(MODULE, handler, 1, "Player settings are off on this server."));
            return true;
        }
        if (!TemucraftArachnophobiaDisplayCount())
        {
            handler->SendSysMessage(Text(player, 81, "Arachnophobia Mode is not set up on this server (the world table mod_temucraft_arachnophobia is missing)."));
            return true;
        }
        if (choice)
        {
            std::string word = *choice;
            std::transform(word.begin(), word.end(), word.begin(), ::tolower);
            bool on = word == "on" || word == "1", off = word == "off" || word == "0";
            if (!on && !off)
            {
                handler->SendSysMessage(Text(player, 82, "Type on or off. Example: .temucraft settings arachnophobia on"));
                return true;
            }
            if (!Offered(S_ARACHNOPHOBIA))
            {
                handler->SendSysMessage(Text(player, 83, "The server decides this one."));
                handler->SendSysMessage(ArachnophobiaStatus(player));
                return true;
            }
            Set(player, S_ARACHNOPHOBIA, on ? 1.0f : 0.0f);
            handler->SendSysMessage(ArachnophobiaStatus(player));
            return true;
        }
        handler->SendSysMessage(Text(player, 84, "Arachnophobia Mode: spiders look like crabs, giant spiders like big crabs, mechanical spiders like hermit crabs, nerubians and crypt fiends like makrura, flying nerubians like wasps and spider mounts like a crab mount. Only you see it; it changes nothing in the game."));
        handler->SendSysMessage(ArachnophobiaStatus(player));
        return true;
    }

    static bool HandleGraveyard(ChatHandler* handler)
    {
        if (cfg.enable)
            GoToNearestGraveyard(handler->GetSession()->GetPlayer());
        return true;
    }
};

class TemucraftPlayerSettings_World : public WorldScript
{
public:
    TemucraftPlayerSettings_World() : WorldScript("TemucraftPlayerSettings_World", { WORLDHOOK_ON_AFTER_CONFIG_LOAD, WORLDHOOK_ON_STARTUP }) { }

    void OnAfterConfigLoad(bool /*reload*/) override
    {
        cfg.enable = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.Enable", true);
        cfg.dungeonKillBonus = std::min<uint32>(sConfigMgr->GetOption<uint32>("Temucraft.PlayerSettings.XP.DungeonKillBonus", 0), 1000);
        cfg.worldChannel = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.WorldChannel.Enable", true);
        cfg.worldChannelName = sConfigMgr->GetOption<std::string>("Temucraft.PlayerSettings.WorldChannel.Name", "World");
        cfg.regenHealthSpell = sConfigMgr->GetOption<uint32>("Temucraft.PlayerSettings.Regen.Spell1", 1269900);
        cfg.regenPowerSpell = sConfigMgr->GetOption<uint32>("Temucraft.PlayerSettings.Regen.Spell2", 1269901);
        cfg.graveyardAlive = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.Graveyard.Alive", true);
        cfg.graveyardDead = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.Graveyard.Dead", true);
        cfg.graveyardAnywhere = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.Graveyard.Anywhere", true);
        cfg.graveyardCooldown = sConfigMgr->GetOption<uint32>("Temucraft.PlayerSettings.Graveyard.Cooldown", 0);
        cfg.combatMaxDefault = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.CombatSkills.Max.Default", false);
        cfg.combatMaxChoice = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.CombatSkills.PlayerChoice", true);
        cfg.arachnophobiaDefault = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.Arachnophobia.Default", false);
        cfg.arachnophobiaChoice = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.Arachnophobia.PlayerChoice", true);
        cfg.otherMountsDefault = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.OtherFactionMounts.Default", false);
        cfg.otherMountsChoice = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.OtherFactionMounts.PlayerChoice", true);
        // the refusal itself is mod-temucraft-account-wide's switch: the line is only offered while it is on
        cfg.otherMountsRestricted = sConfigMgr->GetOption<bool>("Temucraft.AccountWide.Mounts.OwnFactionOnly", true, false);
        cfg.teleportConfirmDefault = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.TeleportConfirm.Default", true);
        cfg.teleportConfirmChoice = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.TeleportConfirm.PlayerChoice", true);
        cfg.chestConfirmDefault = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.ChestConfirm.Default", false);
        cfg.chestConfirmChoice = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.ChestConfirm.PlayerChoice", true);
        cfg.promptReminderDefault = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.PromptReminder.Default", true);
        cfg.promptReminderChoice = sConfigMgr->GetOption<bool>("Temucraft.PlayerSettings.PromptReminder.PlayerChoice", true);

        float xpMax = sConfigMgr->GetOption<float>("Temucraft.PlayerSettings.XP.Max", 3.0f);
        float bgMax = sConfigMgr->GetOption<float>("Temucraft.PlayerSettings.XP.Battleground.Max", 3.0f);
        float repMax = sConfigMgr->GetOption<float>("Temucraft.PlayerSettings.Reputation.Max", 2.0f);
        for (uint8 id = S_XP_KILL; id <= S_XP_PET; ++id)
            cfg.ranges[id] = { 0.0f, xpMax, 1.0f, 1.0f };
        for (uint8 id = S_BG_AV; id <= S_BG_IC; ++id)
            cfg.ranges[id] = { 0.0f, bgMax, 1.0f, 1.0f };
        cfg.ranges[S_REP_GAIN] = { 0.0f, repMax, 1.0f, repMax };

        // Between Blizzard's default and our recommendation, in either order (less rage loss is "more").
        auto between = [](uint8 id, char const* name, float blizzard, float recommended)
        {
            float a = sConfigMgr->GetOption<float>(Acore::StringFormat("Temucraft.PlayerSettings.{}.Default", name), blizzard);
            float b = sConfigMgr->GetOption<float>(Acore::StringFormat("Temucraft.PlayerSettings.{}.Recommended", name), recommended);
            cfg.ranges[id] = { std::min(a, b), std::max(a, b), a, b };
        };
        between(S_REST_INGAME, "Rest.InGame", 1.0f, 2.0f);
        between(S_REST_TAVERN, "Rest.Offline.InTavernOrCity", 1.0f, 2.0f);
        between(S_REST_WILD, "Rest.Offline.InWilderness", 1.0f, 2.0f);
        between(S_REST_MAX, "Rest.MaxBonus", 1.5f, 1.5f);
        between(S_REGEN_HEALTH, "Health", 1.0f, 2.0f);
        between(S_REGEN_MANA, "Mana", 1.0f, 1.5f);
        between(S_RAGE_LOSS, "Rage.Loss", 1.0f, 0.5f);
        between(S_RUNIC_LOSS, "RunicPower.Loss", 1.0f, 0.5f);
        RegisterNativeChoices();
    }

    void OnStartup() override
    {
        LoadGraveyardTeams();
    }
};

// a deleted character's own settings (scope 1) go with it; the account's (scope 0) stay
// OnPlayerDeleteFromDB: only when the character is really removed (not a CharDelete.Method = 1 unlink, which can be
// restored), and in the same transaction as the core's own deletes.
class TemucraftPlayerSettings_Delete : public PlayerScript
{
public:
    TemucraftPlayerSettings_Delete() : PlayerScript("TemucraftPlayerSettings_Delete", { PLAYERHOOK_ON_DELETE_FROM_DB }) { }

    void OnPlayerDeleteFromDB(CharacterDatabaseTransaction trans, uint32 guid) override
    {
        trans->Append("DELETE FROM `mod_temucraft_player_settings` WHERE `scope` = 1 AND `owner` = {}", guid);
    }
};

void AddTemucraftPlayerSettingsScripts()
{
    new TemucraftPlayerSettings_Player();
    new TemucraftPlayerSettings_Command();
    new TemucraftPlayerSettings_World();
    new TemucraftPlayerSettings_Delete();
    new TemucraftPlayerSettings_Window();
}
