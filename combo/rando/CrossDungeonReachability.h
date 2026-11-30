#pragma once
#include "CrossDungeonSeed.h"
#include "CrossEntranceBossMap.h"
#include "MagicMirrorShuffle.h"
#include "MmEntryGate.h"

#include <unordered_set>

namespace ComboRando::CrossDungeon {
struct JointReach {
    std::unordered_set<std::string> oot, mm;
};

// A destination overworld opens only through its reachable portal, never by owned items alone.
// State persists between Advance calls, exact only while owned sets and the overworld never shrink.
template <typename Oracle, typename Query> class JointSearch {
  public:
    JointSearch(const Oracle& oot, const Oracle& mm, Query query) : oracles{ &oot, &mm }, query(std::move(query)) {
    }

    JointReach Advance(const std::vector<std::string>& ootOwned, const std::vector<std::string>& mmOwned,
                       MmOverworld mmOverworld) {
        mmWorld = mmWorld || mmOverworld == MmOverworld::Open;
        const ResetAccess reset{ *oracles[0], *oracles[1] };
        for (int pass = 0; pass < 2050; ++pass) {
            const GameSearch& oot = Search(0, ootOwned, true);
            bool changed = CollectBosses(oot);
            if (oot.isPortalOpen && !mmWorld && mmOverworld != MmOverworld::Shut) {
                mmWorld = true;
                changed = true;
            }
            const GameSearch& mm = Search(1, mmOwned, mmWorld);
            changed |= CollectBosses(mm);
            changed |= CollectArrivals(oot.exits, 0);
            changed |= CollectArrivals(mm.exits, 1);
            if (!changed) {
                JointReach result{ oot.reach, mm.reach };
                MagicMirrorShuffle::AddOotRoute(result.oot, result.mm);
                return result;
            }
        }
        throw std::runtime_error("cross-dungeon oracle did not converge");
    }

  private:
    // The last search of one game, replayed when its access and owned items repeat: a search is pure in them.
    struct GameSearch {
        bool isValid = false;
        std::string access;
        std::vector<std::string> owned;
        std::unordered_set<std::string> reach;
        nlohmann::json exits;
        uint16_t bossClears = 0;
        bool isPortalOpen = true;
    };

    struct ResetAccess {
        const Oracle& oot;
        const Oracle& mm;
        ~ResetAccess() noexcept {
            try {
                constexpr auto empty = "{\"overworld\":true,\"arrivals\":[],\"logicalClears\":0}";
                oot.SetDungeonAccess(empty);
                mm.SetDungeonAccess(empty);
            } catch (...) { std::terminate(); }
        }
    };

    const GameSearch& Search(int game, const std::vector<std::string>& owned, bool world) {
        const Oracle& oracle = *oracles[game];
        GameSearch& last = searches[game];
        std::string access =
            nlohmann::json{ { "overworld", world }, { "arrivals", roots[game] }, { "logicalClears", logicalClears } }
                .dump();
        if (last.isValid && last.access == access && last.owned == owned) {
            return last;
        }
        oracle.SetDungeonAccess(access.c_str());
        last.reach = query(oracle, owned);
        last.exits = ParseExits(oracle);
        last.bossClears = 0;
        if constexpr (HasBossOracle<Oracle>::value) {
            if (oracle.GetBossDefeated) {
                last.bossClears = LogicalBossClears(oracle.GetBossDefeated(), oracle.CrossBossSources);
            }
        }
        last.isPortalOpen = !oracle.GetPortalOpen || oracle.GetPortalOpen() != 0;
        last.access = std::move(access);
        last.owned = owned;
        last.isValid = true;
        return last;
    }

    static nlohmann::json ParseExits(const Oracle& oracle) {
        auto outgoing = nlohmann::json::parse(oracle.GetDungeonExits());
        if (!outgoing.is_array() || outgoing.size() > 1024) {
            throw std::invalid_argument("invalid cross-dungeon oracle exits");
        }
        return outgoing;
    }

    bool CollectBosses(const GameSearch& search) {
        const auto previous = logicalClears;
        logicalClears |= search.bossClears;
        return previous != logicalClears;
    }

    bool CollectArrivals(const nlohmann::json& outgoing, int sourceGame) {
        bool changed = false;
        for (const auto& j : outgoing) {
            auto e = ParseEndpoint(j);
            if (e.game == sourceGame) {
                throw std::invalid_argument("cross-dungeon oracle returned a local exit");
            }
            if constexpr (HasArrivalPolicy<Oracle>::value) {
                const Oracle& destination = *oracles[e.game == 0 ? 0 : 1];
                if (destination.CanEnterArrival && !destination.CanEnterArrival(e.index)) {
                    continue;
                }
            }
            changed |= roots[e.game].insert(e.index).second;
        }
        return changed;
    }

    const Oracle* oracles[2];
    Query query;
    std::set<int32_t> roots[2];
    bool mmWorld = false;
    uint16_t logicalClears = 0;
    GameSearch searches[2];
};

template <typename Oracle, typename Query>
JointReach QueryJoint(const Oracle& oot, const Oracle& mm, const std::vector<std::string>& ootOwned,
                      const std::vector<std::string>& mmOwned, MmOverworld mmOverworld, Query query) {
    return JointSearch<Oracle, Query>(oot, mm, std::move(query)).Advance(ootOwned, mmOwned, mmOverworld);
}

} // namespace ComboRando::CrossDungeon
