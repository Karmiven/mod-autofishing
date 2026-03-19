/*
 * Auto-Fishing Module for AzerothCore 3.3.5a
 *
 * - Player casts fishing -> auto-fishing activates
 * - Bobber timer is overridden to a configurable fixed time
 * - When bobber becomes GO_READY, fish is auto-caught
 * - After catching, fishing is automatically recast
 * - Stops when player moves, enters combat, dies, or bags are full
 * - Toggle with .autofish command
 * - Can be toggled via conf/mod_autofishing.conf
 */

#include "ScriptMgr.h"
#include "Config.h"
#include "Player.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "GameObject.h"
#include "ObjectAccessor.h"
#include "GameTime.h"
#include "Chat.h"
#include "LootMgr.h"
#include "WorldSession.h"

using namespace Acore::ChatCommands;

enum FishingSpells : uint32
{
    FISHING_APPRENTICE   = 7620,
    FISHING_JOURNEYMAN   = 7731,
    FISHING_EXPERT       = 7732,
    FISHING_ARTISAN      = 18248,
    FISHING_MASTER       = 33095,
    FISHING_GRAND_MASTER = 51294
};

static bool IsFishingSpell(uint32 spellId)
{
    switch (spellId)
    {
        case FISHING_APPRENTICE:
        case FISHING_JOURNEYMAN:
        case FISHING_EXPERT:
        case FISHING_ARTISAN:
        case FISHING_MASTER:
        case FISHING_GRAND_MASTER:
            return true;
        default:
            return false;
    }
}

static uint32 GetPlayerFishingSpell(Player* player)
{
    static const uint32 spells[] = {
        FISHING_GRAND_MASTER, FISHING_MASTER, FISHING_ARTISAN,
        FISHING_EXPERT, FISHING_JOURNEYMAN, FISHING_APPRENTICE
    };

    for (uint32 spellId : spells)
        if (player->HasSpell(spellId))
            return spellId;

    return 0;
}

struct AutoFishData
{
    bool active = false;
    bool enabled = true;        // per-player toggle (.autofish command)
    bool bobberAdjusted = false;
    bool caught = false;
    bool bobberReady = false;
    uint32 recastTimer = 0;
    uint32 catchDelayTimer = 0;
    uint32 catchCount = 0;
    int64 castTime = 0;
};

class AutoFishingPlayerScript : public PlayerScript
{
public:
    AutoFishingPlayerScript() : PlayerScript("AutoFishingPlayerScript",
        {
            PLAYERHOOK_ON_SPELL_CAST,
            PLAYERHOOK_ON_UPDATE,
            PLAYERHOOK_ON_LOGOUT
        }) {}

    void OnPlayerSpellCast(Player* player, Spell* spell, bool /*skipCheck*/) override
    {
        if (!_moduleEnabled)
            return;

        if (!spell || !spell->GetSpellInfo())
            return;

        uint32 spellId = spell->GetSpellInfo()->Id;
        if (!IsFishingSpell(spellId))
            return;

        ObjectGuid guid = player->GetGUID();
        AutoFishData& data = _data[guid];

        if (!data.enabled)
            return;

        if (!data.active)
        {
            data.active = true;
            data.catchCount = 0;
            ChatHandler(player->GetSession()).PSendSysMessage("|cFF00FF00[AutoFish]|r Started! Move to stop.");
        }

        data.bobberAdjusted = false;
        data.caught = false;
        data.bobberReady = false;
        data.catchDelayTimer = 0;
        data.recastTimer = 0;
        data.castTime = GameTime::GetGameTime().count();
    }

    void OnPlayerUpdate(Player* player, uint32 diff) override
    {
        if (!_moduleEnabled)
            return;

        ObjectGuid guid = player->GetGUID();
        auto it = _data.find(guid);
        if (it == _data.end() || !it->second.active)
            return;

        AutoFishData& data = it->second;

        if (!player->IsAlive())
        {
            StopFishing(player, data, "Stopped: you died.");
            return;
        }

        if (player->IsInCombat())
        {
            StopFishing(player, data, "Stopped: in combat.");
            return;
        }

        // After catch: wait then recast
        if (data.caught)
        {
            data.recastTimer += diff;
            if (data.recastTimer >= _recastDelayMs)
            {
                data.caught = false;
                data.recastTimer = 0;

                if (player->HasUnitState(UNIT_STATE_CASTING))
                    return;

                // Check inventory space before recasting
                if (player->GetFreeInventorySpace() == 0)
                {
                    StopFishing(player, data, "Stopped: bags are full.");
                    return;
                }

                uint32 fishSpell = GetPlayerFishingSpell(player);
                if (!fishSpell)
                {
                    StopFishing(player, data, "Stopped: no fishing skill.");
                    return;
                }

                player->CastSpell(player, fishSpell, false);
            }
            return;
        }

        int64 now = GameTime::GetGameTime().count();
        int64 elapsed = now - data.castTime;

        // Grace period: first 2 seconds after cast, don't check anything
        // (channel may not have started yet)
        if (elapsed < 2)
            return;

        // Check channeling
        Spell* channeled = player->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
        if (!channeled || !channeled->GetSpellInfo() || !IsFishingSpell(channeled->GetSpellInfo()->Id))
        {
            StopFishing(player, data, "Stopped.");
            return;
        }

        // Find bobber
        ObjectGuid bobberGuid = player->GetGuidValue(UNIT_FIELD_CHANNEL_OBJECT);
        if (bobberGuid.IsEmpty())
            return;

        GameObject* bobber = ObjectAccessor::GetGameObject(*player, bobberGuid);
        if (!bobber)
            return;

        // Override bobber respawn time once for fixed activation
        if (!data.bobberAdjusted)
        {
            data.bobberAdjusted = true;

            // GO_READY triggers when: GameTime > respawnTime - FISHING_BOBBER_READY_TIME(5)
            // Note: strict '>' means we need -1 to avoid off-by-one
            // Channel lasts 20 sec, so _bobberActivateSec must be <= 17 for safety
            // SetRespawnTime(n) sets respawnTime = now + n
            int64 targetRespawn = data.castTime + _bobberActivateSec + FISHING_BOBBER_READY_TIME - 1;
            int32 remaining = static_cast<int32>(targetRespawn - now);

            if (remaining < FISHING_BOBBER_READY_TIME)
                remaining = FISHING_BOBBER_READY_TIME;

            bobber->SetRespawnTime(remaining);
        }

        // Auto-catch when bobber is ready (with visual delay)
        if (bobber->getLootState() == GO_READY)
        {
            if (!data.bobberReady)
            {
                // Bobber just started splashing — wait before catching
                data.bobberReady = true;
                data.catchDelayTimer = 0;
                return;
            }

            data.catchDelayTimer += diff;
            if (data.catchDelayTimer < _catchDelayMs)
                return;

            bobber->Use(player);
            player->UpdateFishingSkill();

            // Auto-loot: collect all items from the fishing loot
            ObjectGuid lootGuid = player->GetLootGUID();
            if (!lootGuid.IsEmpty())
            {
                GameObject* lootGO = player->GetMap()->GetGameObject(lootGuid);
                if (lootGO)
                {
                    Loot* loot = &lootGO->loot;
                    uint32 maxSlot = loot->GetMaxSlotInLootFor(player);
                    for (uint32 i = 0; i < maxSlot; ++i)
                    {
                        InventoryResult msg;
                        player->StoreLootItem(i, loot, msg);
                    }
                }
                player->GetSession()->DoLootRelease(lootGuid);
            }

            data.caught = true;
            data.catchCount++;
            data.recastTimer = 0;
            data.bobberReady = false;
            data.catchDelayTimer = 0;
        }
    }

    void OnPlayerLogout(Player* player) override
    {
        _data.erase(player->GetGUID());
    }

    // Public interface for command and config
    AutoFishData& GetData(ObjectGuid guid) { return _data[guid]; }

    static void LoadConfig()
    {
        _moduleEnabled = sConfigMgr->GetOption<bool>("AutoFishing.Enable", true);
        _bobberActivateSec = sConfigMgr->GetOption<uint32>("AutoFishing.BobberActivateSec", 14);
        _recastDelayMs = sConfigMgr->GetOption<uint32>("AutoFishing.RecastDelayMs", 1500);
        _catchDelayMs = sConfigMgr->GetOption<uint32>("AutoFishing.CatchDelayMs", 2000);
    }

    static bool IsModuleEnabled() { return _moduleEnabled; }

private:
    void StopFishing(Player* player, AutoFishData& data, const char* reason)
    {
        uint32 count = data.catchCount;
        data.active = false;
        data.caught = false;
        data.bobberAdjusted = false;
        data.bobberReady = false;
        data.recastTimer = 0;
        data.catchDelayTimer = 0;
        data.castTime = 0;

        if (count > 0)
            ChatHandler(player->GetSession()).PSendSysMessage("|cFF00FF00[AutoFish]|r {} Caught: {}.", reason, count);
        else
            ChatHandler(player->GetSession()).PSendSysMessage("|cFF00FF00[AutoFish]|r {}", reason);

        data.catchCount = 0;
    }

    std::unordered_map<ObjectGuid, AutoFishData> _data;

    static bool _moduleEnabled;
    static uint32 _bobberActivateSec;
    static uint32 _recastDelayMs;
    static uint32 _catchDelayMs;
};

bool AutoFishingPlayerScript::_moduleEnabled = true;
uint32 AutoFishingPlayerScript::_bobberActivateSec = 14;
uint32 AutoFishingPlayerScript::_recastDelayMs = 1500;
uint32 AutoFishingPlayerScript::_catchDelayMs = 2000;

// Store pointer for command access
static AutoFishingPlayerScript* sAutoFishingScript = nullptr;

class AutoFishingCommandScript : public CommandScript
{
public:
    AutoFishingCommandScript() : CommandScript("AutoFishingCommandScript") {}

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable commandTable =
        {
            { "autofish", HandleAutoFishCommand, SEC_PLAYER, Console::No }
        };
        return commandTable;
    }

    static bool HandleAutoFishCommand(ChatHandler* handler)
    {
        if (!AutoFishingPlayerScript::IsModuleEnabled())
        {
            handler->PSendSysMessage("|cFF00FF00[AutoFish]|r Module is disabled.");
            return true;
        }

        Player* player = handler->GetPlayer();
        if (!player || !sAutoFishingScript)
            return false;

        AutoFishData& data = sAutoFishingScript->GetData(player->GetGUID());
        data.enabled = !data.enabled;

        if (data.enabled)
            handler->PSendSysMessage("|cFF00FF00[AutoFish]|r Enabled. Cast fishing to start.");
        else
        {
            if (data.active)
            {
                uint32 count = data.catchCount;
                data.active = false;
                data.caught = false;
                data.bobberAdjusted = false;
                data.bobberReady = false;
                data.recastTimer = 0;
                data.catchDelayTimer = 0;
                data.castTime = 0;

                if (count > 0)
                    handler->PSendSysMessage("|cFF00FF00[AutoFish]|r Disabled. Caught: {}.", count);
                else
                    handler->PSendSysMessage("|cFF00FF00[AutoFish]|r Disabled.");

                data.catchCount = 0;
            }
            else
                handler->PSendSysMessage("|cFF00FF00[AutoFish]|r Disabled.");
        }

        return true;
    }
};

class AutoFishingWorldScript : public WorldScript
{
public:
    AutoFishingWorldScript() : WorldScript("AutoFishingWorldScript") {}

    void OnAfterConfigLoad(bool /*reload*/) override
    {
        AutoFishingPlayerScript::LoadConfig();
    }
};

void Addmod_autofishingScripts()
{
    new AutoFishingWorldScript();
    sAutoFishingScript = new AutoFishingPlayerScript();
    new AutoFishingCommandScript();
}
