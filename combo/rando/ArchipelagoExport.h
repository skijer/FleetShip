#pragma once

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

#include "ComboPlaythrough.h"
#include "CrossWorldRando.h"
#include "MagicMirrorShuffle.h"
#include "MmEntryGate.h"

// Turns a finished Fleet fill into an Archipelago slot: its free checks become locations, their items the slot's
// pool, and each location's logic a list of item sets that reach it, measured with the games' own oracles.
namespace ComboRando::Archipelago {

inline constexpr const char* kGameName = "Fleet";
inline constexpr const char* kForeignKeyPrefix = "archipelago:";
inline constexpr int kExportFormat = 1;
inline constexpr const char* kGanonCheck = "Ganon";
inline constexpr const char* kMajoraCheck = "Moon Majora Pot 01";

inline std::string QualifiedName(GameId game, const std::string& name) {
    return (game == GAME_OOT ? "OoT: " : "MM: ") + name;
}

inline const char* GameKey(GameId game) {
    return game == GAME_OOT ? "oot" : "mm";
}

// Ids stay the same across exports, so one installed apworld keeps serving later seeds of the same games.
inline int64_t NameId(const std::string& name) {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char character : name) {
        hash = (hash ^ character) * 1099511628211ULL;
    }
    const int64_t id = static_cast<int64_t>(hash & ((uint64_t{ 1 } << 53) - 1));
    return id == 0 ? 1 : id;
}

inline std::string ForeignKey(int player, int64_t item) {
    return std::string(kForeignKeyPrefix) + std::to_string(player) + ":" + std::to_string(item);
}

inline bool IsForeignKey(const std::string& item) {
    return item.starts_with(kForeignKeyPrefix);
}

struct ItemFacts {
    bool advancement = false;
    bool major = false;
    std::string category;
    bool song = false;
};

using FactsByName = std::map<std::pair<GameId, std::string>, ItemFacts>;

inline FactsByName ReadItemFacts(const std::string& ootDump, const std::string& mmDump) {
    FactsByName facts;
    const std::pair<GameId, const std::string*> dumps[] = { { GAME_OOT, &ootDump }, { GAME_MM, &mmDump } };
    for (const auto& [game, text] : dumps) {
        const nlohmann::json dump = nlohmann::json::parse(*text, nullptr, false);
        if (!dump.is_object()) {
            continue;
        }
        for (const auto& item : dump.value("items", nlohmann::json::array())) {
            ItemFacts& entry = facts[{ game, item.value("name", std::string{}) }];
            entry.advancement |= item.value("advancement", false);
            entry.song |= item.value("song", false);
        }
        for (const char* section : { "pool", "fixed" }) {
            for (const auto& item : dump.value(section, nlohmann::json::array())) {
                const std::string name = item.value(section == std::string("pool") ? "name" : "item", std::string{});
                ItemFacts& entry = facts[{ game, name }];
                const bool advancement = item.value("advancement", true);
                entry.advancement |= advancement;
                entry.major |= item.value("major", advancement);
                if (entry.category.empty()) {
                    entry.category = item.value("category", std::string{});
                }
            }
        }
    }
    return facts;
}

struct ExportInput {
    std::string fillSpoiler;
    std::string ootDump;
    std::string mmDump;
    OracleFns ootOracle;
    OracleFns mmOracle;
    bool portalGated = true;
    bool mmStart = false;
    CwGoal goal;
    // When set, the goal is owning this item instead of the boss or hunt goal.
    std::string goalItem;
    GameId goalItemGame = GAME_OOT;
    uint64_t sharedMask = 0;
    std::string unsharedSpec;
    std::string songs = "native";
    std::string exportId;
    std::string mode;
};

using ItemKey = std::pair<GameId, std::string>;

// Item copies owned together; a name listed twice is owned twice.
using ItemList = std::vector<ItemKey>;

// Item copies a rule asks for, by item.
using Need = std::map<ItemKey, int>;

inline ItemList ItemsOf(const std::vector<CwPlacedItem>& placements) {
    ItemList items;
    for (const CwPlacedItem& placed : placements) {
        items.emplace_back(placed.itemGame, placed.item);
    }
    return items;
}

inline Need CountItems(const ItemList& items) {
    Need counts;
    for (const ItemKey& item : items) {
        counts[item]++;
    }
    return counts;
}

inline ItemList ExpandNeed(const Need& need) {
    ItemList items;
    for (const auto& [item, count] : need) {
        items.insert(items.end(), static_cast<size_t>(count), item);
    }
    return items;
}

inline size_t CountCopies(const Need& need) {
    size_t total = 0;
    for (const auto& [item, count] : need) {
        total += static_cast<size_t>(count);
    }
    return total;
}

inline Need MaxNeed(Need left, const Need& right) {
    for (const auto& [item, count] : right) {
        int& kept = left[item];
        kept = std::max(kept, count);
    }
    return left;
}

inline int CountOf(const Need& need, const ItemKey& item) {
    const auto found = need.find(item);
    return found == need.end() ? 0 : found->second;
}

// Splits ordered items into the copies wanted (earliest first) and the rest, both keeping their order.
inline void SplitInOrder(const ItemList& ordered, Need wanted, ItemList& picked, ItemList& rest) {
    for (const ItemKey& item : ordered) {
        int& left = wanted[item];
        if (left > 0) {
            picked.push_back(item);
            left--;
        } else {
            rest.push_back(item);
        }
    }
}

inline ItemList Joined(ItemList first, const ItemList& second) {
    first.insert(first.end(), second.begin(), second.end());
    return first;
}

// A set of checks by the Reacher's interned check index.
class CheckSet {
  public:
    void Insert(uint32_t index) {
        const size_t word = index / 64;
        if (word >= mWords.size()) {
            mWords.resize(word + 1, 0);
        }
        mWords[word] |= uint64_t{ 1 } << (index % 64);
    }

    bool Contains(uint32_t index) const {
        const size_t word = index / 64;
        return word < mWords.size() && ((mWords[word] >> (index % 64)) & 1) != 0;
    }

    size_t Count() const {
        size_t total = 0;
        for (uint64_t word : mWords) {
            total += static_cast<size_t>(std::popcount(word));
        }
        return total;
    }

  private:
    std::vector<uint64_t> mWords;
};

struct Reach {
    CheckSet oot;
    CheckSet mm;
    bool isGoalMet = false;
    std::vector<bool> collectedLocked;
    bool isPortalOpen = false;

    const CheckSet& Of(GameId game) const {
        return game == GAME_OOT ? oot : mm;
    }
};

// Forced placements such as Link's Pocket: the fill owns their items from the start, and the oracles may not
// report their checks as reachable.
inline std::set<std::pair<GameId, std::string>> StartKnownChecks(const nlohmann::json& fillSpoiler) {
    std::set<std::pair<GameId, std::string>> known;
    if (!fillSpoiler.is_object()) {
        return known;
    }
    for (const auto& entry : fillSpoiler.value("startKnown", nlohmann::json::array())) {
        known.insert({ entry.value("checkGame", "oot") == "mm" ? GAME_MM : GAME_OOT, entry.value("checkName", "") });
    }
    return known;
}

// One reachability search over both games, collecting locked placements as their checks open, the way the
// playthrough walks a seed.
class Reacher {
  public:
    Reacher(const ExportInput& input, std::vector<CwPlacedItem> locked)
        : mInput(input), mLocked(std::move(locked)),
          mStartKnown(StartKnownChecks(nlohmann::json::parse(input.fillSpoiler, nullptr, false))),
          mGroups(BuildSharedItemGroups(ResolveSharedPairs(input.unsharedSpec, input.mmDump, input.ootDump),
                                        SharedMaskForSpoiler(input.fillSpoiler, input.sharedMask))),
          mEntryItems(MmEntryItems(input.mmDump)), mIsMmOpenFromStart(!input.portalGated || input.mmStart),
          mIsCrossDungeon(input.ootOracle.SetDungeonAccess && input.mmOracle.SetDungeonAccess) {
        for (const CwPlacedItem& placed : mLocked) {
            mLockedCheckIds.push_back(CheckId(placed.checkGame, placed.check));
        }
        mGanonId = CheckId(GAME_OOT, kGanonCheck);
        mMajoraId = CheckId(GAME_MM, kMajoraCheck);
        mMirrorProbeId = CheckId(GAME_OOT, MagicMirrorShuffle::kOotAccessProbe);
        mMirrorStumpId = CheckId(GAME_MM, MagicMirrorShuffle::kMmStumpCheck);
    }

    // A known subset's reach starts the search: reach only grows with items, so what the subset collected is
    // collected again, and the oracle is not asked to rediscover it round by round.
    const Reach& Query(const ItemList& owned, const Reach* knownSubset = nullptr) {
        std::string key = OwnedKey(owned);
        if (const auto known = mMemo.find(key); known != mMemo.end()) {
            return known->second;
        }
        std::vector<std::string> ootOwned;
        std::vector<std::string> mmOwned;
        for (const auto& [game, item] : owned) {
            (game == GAME_OOT ? ootOwned : mmOwned).push_back(item);
        }
        mQueries++;
        return mMemo.emplace(std::move(key), Search(std::move(ootOwned), std::move(mmOwned), knownSubset))
            .first->second;
    }

    uint32_t CheckId(GameId game, const std::string& check) {
        auto& ids = mCheckIds[game == GAME_OOT ? 0 : 1];
        return ids.emplace(check, static_cast<uint32_t>(ids.size())).first->second;
    }

    bool Has(const Reach& reach, GameId game, const std::string& check) const {
        const auto& ids = mCheckIds[game == GAME_OOT ? 0 : 1];
        const auto found = ids.find(check);
        return found != ids.end() && reach.Of(game).Contains(found->second);
    }

    std::string DescribeCost() const {
        return std::to_string(mQueries) + " searches, " + std::to_string(mOracleCalls) + " oracle calls in " +
               std::to_string(mOracleMs) + " ms";
    }

  private:
    struct GameReach {
        CheckSet checks;
        bool isPortalOpen = false;
    };

    std::string OwnedKey(const ItemList& owned) {
        std::vector<uint32_t> ids;
        ids.reserve(owned.size());
        for (const ItemKey& item : owned) {
            ids.push_back(mItemIds.emplace(item, static_cast<uint32_t>(mItemIds.size())).first->second);
        }
        return PackedKey(std::move(ids));
    }

    static std::string PackedKey(std::vector<uint32_t> ids) {
        std::sort(ids.begin(), ids.end());
        std::string key;
        key.reserve(ids.size() * 3);
        for (uint32_t id : ids) {
            key.push_back(static_cast<char>(id & 0xFF));
            key.push_back(static_cast<char>((id >> 8) & 0xFF));
            key.push_back(static_cast<char>((id >> 16) & 0xFF));
        }
        return key;
    }

    CheckSet ToCheckSet(GameId game, const std::unordered_set<std::string>& checks) {
        CheckSet set;
        for (const std::string& check : checks) {
            set.Insert(CheckId(game, check));
        }
        return set;
    }

    // Outside cross dungeons an oracle answer depends only on the items it sees, so equal views share one answer.
    const GameReach& QueryGame(GameId game, const std::vector<std::string>& seen) {
        const int slot = game == GAME_OOT ? 0 : 1;
        std::vector<uint32_t> ids;
        ids.reserve(seen.size());
        for (const std::string& item : seen) {
            ids.push_back(mSeenIds[slot].emplace(item, static_cast<uint32_t>(mSeenIds[slot].size())).first->second);
        }
        std::string key = PackedKey(std::move(ids));
        if (const auto known = mGameMemo[slot].find(key); known != mGameMemo[slot].end()) {
            return known->second;
        }
        const OracleFns& oracle = game == GAME_OOT ? mInput.ootOracle : mInput.mmOracle;
        const auto oracleStart = std::chrono::steady_clock::now();
        mOracleCalls++;
        GameReach answer;
        answer.checks = ToCheckSet(game, QueryReachable(oracle, seen));
        // The portal bit describes the oracle's last query, so it is read before anything else asks it.
        answer.isPortalOpen = game == GAME_OOT && oracle.GetPortalOpen != nullptr && OraclePortalOpen(oracle);
        AddOracleTime(oracleStart);
        return mGameMemo[slot].emplace(std::move(key), std::move(answer)).first->second;
    }

    void AddOracleTime(std::chrono::steady_clock::time_point start) {
        mOracleMs +=
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    }

    // Both games' checks for one round of owned items; isPortalOpen latches once MM opens.
    Reach ReachRound(const std::vector<std::string>& ootOwned, const std::vector<std::string>& mmOwned,
                     bool& isPortalOpen) {
        std::vector<std::string> ootSeen;
        std::vector<std::string> mmSeen;
        SharedOwnedViews(mGroups, ootOwned, mmOwned, ootSeen, mmSeen);
        Reach reach;
        if (mIsCrossDungeon) {
            const auto oracleStart = std::chrono::steady_clock::now();
            mOracleCalls++;
            const MmOverworld overworld = ResolveMmOverworld(mIsMmOpenFromStart, mEntryItems, mmSeen);
            const auto joint =
                CrossDungeon::QueryJoint(mInput.ootOracle, mInput.mmOracle, ootSeen, mmSeen, overworld, QueryReachable);
            AddOracleTime(oracleStart);
            reach.oot = ToCheckSet(GAME_OOT, joint.oot);
            reach.mm = ToCheckSet(GAME_MM, joint.mm);
        } else {
            const GameReach& oot = QueryGame(GAME_OOT, ootSeen);
            reach.oot = oot.checks;
            isPortalOpen = isPortalOpen || (oot.isPortalOpen && OwnsMmEntryItems(mEntryItems, mmSeen));
            if (isPortalOpen) {
                reach.mm = QueryGame(GAME_MM, mmSeen).checks;
            }
        }
        if (reach.oot.Contains(mMirrorProbeId)) {
            reach.mm.Insert(mMirrorStumpId);
        }
        return reach;
    }

    void CollectLocked(size_t index, std::vector<bool>& collected, std::vector<std::string>& ootOwned,
                       std::vector<std::string>& mmOwned) const {
        const CwPlacedItem& placed = mLocked[index];
        collected[index] = true;
        (placed.itemGame == GAME_OOT ? ootOwned : mmOwned).push_back(placed.item);
    }

    Reach Search(std::vector<std::string> ootOwned, std::vector<std::string> mmOwned, const Reach* knownSubset) {
        std::vector<bool> collected(mLocked.size(), false);
        bool isPortalOpen = mIsMmOpenFromStart || (knownSubset != nullptr && knownSubset->isPortalOpen);
        for (size_t index = 0; index < mLocked.size(); index++) {
            const bool isStartKnown = mStartKnown.contains({ mLocked[index].checkGame, mLocked[index].check });
            const bool isKnown = knownSubset != nullptr ? knownSubset->collectedLocked[index] : isStartKnown;
            if (isKnown) {
                CollectLocked(index, collected, ootOwned, mmOwned);
            }
        }
        while (true) {
            Reach reach = ReachRound(ootOwned, mmOwned, isPortalOpen);
            bool hasGrown = false;
            for (size_t index = 0; index < mLocked.size(); index++) {
                if (collected[index] || !reach.Of(mLocked[index].checkGame).Contains(mLockedCheckIds[index])) {
                    continue;
                }
                CollectLocked(index, collected, ootOwned, mmOwned);
                hasGrown = true;
            }
            if (hasGrown) {
                continue;
            }
            reach.isGoalMet = IsGoalMet(reach, ootOwned, mmOwned);
            reach.collectedLocked = std::move(collected);
            reach.isPortalOpen = isPortalOpen;
            return reach;
        }
    }

    bool IsGoalMet(const Reach& reach, const std::vector<std::string>& ootOwned,
                   const std::vector<std::string>& mmOwned) const {
        if (!mInput.goalItem.empty()) {
            const auto& owned = mInput.goalItemGame == GAME_OOT ? ootOwned : mmOwned;
            return std::find(owned.begin(), owned.end(), mInput.goalItem) != owned.end();
        }
        if (mInput.goal.hunt) {
            return CountOwnedTriforcePieces(ootOwned, mmOwned) >= mInput.goal.required;
        }
        return IsBossGoalMet(mInput.goal, reach.oot.Contains(mGanonId), reach.mm.Contains(mMajoraId));
    }

    const ExportInput& mInput;
    std::vector<CwPlacedItem> mLocked;
    std::vector<uint32_t> mLockedCheckIds;
    std::set<std::pair<GameId, std::string>> mStartKnown;
    std::vector<CwSharedGroup> mGroups;
    std::vector<std::string> mEntryItems;
    bool mIsMmOpenFromStart;
    bool mIsCrossDungeon;
    std::unordered_map<std::string, uint32_t> mCheckIds[2];
    std::unordered_map<std::string, uint32_t> mSeenIds[2];
    std::map<ItemKey, uint32_t> mItemIds;
    uint32_t mGanonId = 0;
    uint32_t mMajoraId = 0;
    uint32_t mMirrorProbeId = 0;
    uint32_t mMirrorStumpId = 0;
    std::unordered_map<std::string, Reach> mMemo;
    std::unordered_map<std::string, GameReach> mGameMemo[2];
    size_t mQueries = 0;
    size_t mOracleCalls = 0;
    long long mOracleMs = 0;
};

struct Target {
    GameId game = GAME_OOT;
    std::string check;
    uint32_t checkId = 0;
    bool isGoal = false;

    bool IsMet(const Reach& reach) const {
        return isGoal ? reach.isGoalMet : reach.Of(game).Contains(checkId);
    }
};

inline bool AreAllMet(const std::vector<const Target*>& targets, const Reach& reach) {
    return std::all_of(targets.begin(), targets.end(), [&](const Target* target) { return target->IsMet(reach); });
}

// Binary-searches the shortest prefix of rest that still meets the targets and keeps its last item, until base and
// the kept items alone meet them. Assumes base plus all of rest meets the targets.
inline ItemList FindWitnessByPrefix(Reacher& reacher, const std::vector<const Target*>& targets, const ItemList& base,
                                    ItemList rest) {
    ItemList witness;
    const auto ownedWith = [&](size_t restCount) {
        ItemList owned = Joined(base, witness);
        owned.insert(owned.end(), rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(restCount));
        return owned;
    };
    const Reach* floor = &reacher.Query(ownedWith(0));
    while (!AreAllMet(targets, *floor)) {
        size_t lacking = 0;
        size_t enough = rest.size();
        const Reach* lackingReach = floor;
        while (enough - lacking > 1) {
            const size_t middle = lacking + (enough - lacking) / 2;
            const Reach& reach = reacher.Query(ownedWith(middle), lackingReach);
            if (AreAllMet(targets, reach)) {
                enough = middle;
            } else {
                lacking = middle;
                lackingReach = &reach;
            }
        }
        witness.push_back(rest[enough - 1]);
        rest.resize(enough - 1);
        floor = &reacher.Query(ownedWith(0), floor);
    }
    return witness;
}

// Tries dropping each candidate, newest first. Assumes base plus all candidates meets the targets.
inline ItemList PruneOneAtATime(Reacher& reacher, const std::vector<const Target*>& targets, const ItemList& base,
                                ItemList candidates) {
    const Reach& baseReach = reacher.Query(base);
    for (size_t index = candidates.size(); index-- > 0;) {
        ItemList trial = base;
        for (size_t other = 0; other < candidates.size(); other++) {
            if (other != index) {
                trial.push_back(candidates[other]);
            }
        }
        if (AreAllMet(targets, reacher.Query(trial, &baseReach))) {
            candidates.erase(candidates.begin() + static_cast<std::ptrdiff_t>(index));
        }
    }
    return candidates;
}

// The candidates base still needs to meet the targets, each one of them necessary.
inline ItemList MinimalExtras(Reacher& reacher, const std::vector<const Target*>& targets, const ItemList& base,
                              ItemList candidates) {
    constexpr size_t kOneAtATimeLimit = 48;
    if (candidates.size() <= kOneAtATimeLimit) {
        return PruneOneAtATime(reacher, targets, base, std::move(candidates));
    }
    return FindWitnessByPrefix(reacher, targets, base, std::move(candidates));
}

// One playthrough sphere: the order's first `end` items and what they reach.
struct Sphere {
    size_t end = 0;
    const Reach* reach = nullptr;
};

struct Playthrough {
    std::vector<CwPlacedItem> order;
    std::vector<Sphere> spheres;
};

// Progression in the order the seed's own playthrough collects it, sphere by sphere; the last sphere owns it all.
inline Playthrough PlaythroughOrder(Reacher& reacher, const std::vector<CwPlacedItem>& progression) {
    Playthrough play;
    std::vector<bool> isTaken(progression.size(), false);
    const Reach* reach = &reacher.Query({});
    play.spheres.push_back({ 0, reach });
    while (play.order.size() < progression.size()) {
        const size_t sphereStart = play.order.size();
        for (size_t index = 0; index < progression.size(); index++) {
            if (!isTaken[index] && reacher.Has(*reach, progression[index].checkGame, progression[index].check)) {
                isTaken[index] = true;
                play.order.push_back(progression[index]);
            }
        }
        if (play.order.size() == sphereStart) {
            for (size_t index = 0; index < progression.size(); index++) {
                if (!isTaken[index]) {
                    isTaken[index] = true;
                    play.order.push_back(progression[index]);
                }
            }
        }
        reach = &reacher.Query(ItemsOf(play.order), reach);
        play.spheres.push_back({ play.order.size(), reach });
    }
    return play;
}

// The first sphere whose reach meets each target.
inline std::vector<size_t> UnlockSpheres(const std::vector<Target>& targets, const std::vector<Sphere>& spheres) {
    std::vector<size_t> unlocks(targets.size(), spheres.size() - 1);
    for (size_t index = 0; index < targets.size(); index++) {
        for (size_t sphere = 0; sphere < spheres.size(); sphere++) {
            if (targets[index].IsMet(*spheres[sphere].reach)) {
                unlocks[index] = sphere;
                break;
            }
        }
    }
    return unlocks;
}

// Per target, the copies whose removal from the whole progression loses it: every rule holds at least these.
inline std::vector<Need> NecessaryItems(Reacher& reacher, const std::vector<Target>& targets,
                                        const std::vector<CwPlacedItem>& progression, const Playthrough& play) {
    const ItemList all = ItemsOf(progression);
    const Need copies = CountItems(all);
    std::vector<Need> needs(targets.size());
    for (const auto& [name, count] : copies) {
        for (int kept = 0; kept < count; kept++) {
            Need removed = { { name, count - kept } };
            ItemList owned;
            ItemList dropped;
            SplitInOrder(all, removed, dropped, owned);
            // The deepest sphere still holding at most `kept` copies is a subset to resume from.
            const Reach* subset = play.spheres.front().reach;
            int seen = 0;
            size_t next = 0;
            for (const Sphere& sphere : play.spheres) {
                for (; next < sphere.end; next++) {
                    seen += ItemKey{ play.order[next].itemGame, play.order[next].item } == name ? 1 : 0;
                }
                if (seen > kept) {
                    break;
                }
                subset = sphere.reach;
            }
            const Reach& reach = reacher.Query(owned, subset);
            bool isAnyLost = false;
            for (size_t index = 0; index < targets.size(); index++) {
                if (!targets[index].IsMet(reach)) {
                    needs[index][name] = kept + 1;
                    isAnyLost = true;
                }
            }
            if (!isAnyLost) {
                break;
            }
        }
    }
    return needs;
}

struct SphereInput {
    std::vector<const Target*> targets;
    std::vector<const Need*> needs;
    ItemList prefix;
    ItemList previousWitness;
    ItemList newItems;
};

// One item set meeting every target of the sphere: the previous sphere's witness plus the sphere's new items is
// tried first, the rest of the prefix only fills what it lacks.
inline ItemList FindSphereWitness(Reacher& reacher, const SphereInput& sphere, const Need& protectedNeed) {
    const ItemList base = ExpandNeed(protectedNeed);
    Need carried = CountItems(Joined(sphere.previousWitness, sphere.newItems));
    carried = MaxNeed(std::move(carried), protectedNeed);
    for (const auto& [item, count] : protectedNeed) {
        carried[item] -= count;
    }
    ItemList carriedExtras;
    ItemList rest;
    SplitInOrder(sphere.prefix, carried, carriedExtras, rest);
    ItemList restOnly;
    ItemList baseCopies;
    SplitInOrder(rest, protectedNeed, baseCopies, restOnly);
    const ItemList floor = Joined(base, carriedExtras);
    ItemList added;
    if (!AreAllMet(sphere.targets, reacher.Query(floor))) {
        added = FindWitnessByPrefix(reacher, sphere.targets, floor, std::move(restOnly));
    }
    const ItemList protectedItems = Joined(base, added);
    return Joined(protectedItems, MinimalExtras(reacher, sphere.targets, protectedItems, std::move(carriedExtras)));
}

struct RuleCandidate {
    Need need;
    const Reach* reach = nullptr;
};

// The witness copies a target cannot lose; shared or interchangeable items can leave it short of a rule.
inline Need CoreOf(const Target& target, const Need& need, const Need& witnessCounts,
                   const std::map<ItemKey, const Reach*>& withoutOne) {
    Need core;
    for (const auto& [item, count] : witnessCounts) {
        const auto lost = withoutOne.find(item);
        const bool isNecessary = lost == withoutOne.end() || !target.IsMet(*lost->second);
        const int kept = isNecessary ? count : CountOf(need, item);
        if (kept > 0) {
            core[item] = kept;
        }
    }
    return core;
}

// Adds the fewest witness items the core lacks; items earlier repairs added are tried first, as targets of one
// sphere often lack the same alternative.
inline ItemList RepairCore(Reacher& reacher, const std::vector<const Target*>& targets, const Need& core,
                           const ItemList& witness, Need& hints) {
    ItemList coreCopies;
    ItemList rest;
    SplitInOrder(witness, core, coreCopies, rest);
    ItemList hinted;
    ItemList unhinted;
    SplitInOrder(rest, hints, hinted, unhinted);
    const bool isHintEnough = !hinted.empty() && AreAllMet(targets, reacher.Query(Joined(coreCopies, hinted)));
    const ItemList added = FindWitnessByPrefix(reacher, targets, coreCopies, isHintEnough ? hinted : rest);
    hints = MaxNeed(std::move(hints), CountItems(added));
    return Joined(coreCopies, added);
}

// Each target's rule: its core when a query confirms it; else the smallest confirmed core that meets it; else the
// core plus the fewest witness items that make it pass.
inline std::vector<Need> DeriveSphereRules(Reacher& reacher, const SphereInput& sphere, const ItemList& witness,
                                           size_t& repairs) {
    const Need witnessCounts = CountItems(witness);
    std::map<ItemKey, const Reach*> withoutOne;
    for (const auto& [item, count] : witnessCounts) {
        const bool isKnownForAll = std::all_of(sphere.needs.begin(), sphere.needs.end(),
                                               [&](const Need* need) { return CountOf(*need, item) == count; });
        if (isKnownForAll) {
            continue;
        }
        withoutOne[item] = nullptr;
    }
    // Every probe owns the witness less one copy of each probed item, so that set's reach resumes them all.
    Need shared = witnessCounts;
    for (const auto& [item, probe] : withoutOne) {
        shared[item]--;
    }
    const Reach& sharedReach = reacher.Query(ExpandNeed(shared));
    for (auto& [item, probe] : withoutOne) {
        Need reduced = witnessCounts;
        reduced[item]--;
        probe = &reacher.Query(ExpandNeed(reduced), &sharedReach);
    }
    std::vector<Need> rules(sphere.targets.size());
    std::vector<RuleCandidate> confirmed;
    std::map<Need, std::vector<size_t>> unconfirmed;
    Need hints;
    for (size_t index = 0; index < sphere.targets.size(); index++) {
        Need core = CoreOf(*sphere.targets[index], *sphere.needs[index], witnessCounts, withoutOne);
        const Reach& coreReach = reacher.Query(ExpandNeed(core));
        if (sphere.targets[index]->IsMet(coreReach)) {
            confirmed.push_back({ core, &coreReach });
            rules[index] = std::move(core);
        } else {
            unconfirmed[std::move(core)].push_back(index);
        }
    }
    for (const auto& [core, members] : unconfirmed) {
        std::vector<const Target*> targets;
        std::vector<size_t> repaired;
        for (size_t index : members) {
            const RuleCandidate* smallest = nullptr;
            for (const RuleCandidate& candidate : confirmed) {
                const bool isSmaller = smallest == nullptr || CountCopies(candidate.need) < CountCopies(smallest->need);
                if (isSmaller && sphere.targets[index]->IsMet(*candidate.reach)) {
                    smallest = &candidate;
                }
            }
            if (smallest != nullptr) {
                rules[index] = smallest->need;
            } else {
                targets.push_back(sphere.targets[index]);
                repaired.push_back(index);
            }
        }
        if (targets.empty()) {
            continue;
        }
        repairs += targets.size();
        const ItemList ruleCopies = RepairCore(reacher, targets, core, witness, hints);
        const Need rule = CountItems(ruleCopies);
        for (size_t index : repaired) {
            rules[index] = rule;
        }
        confirmed.push_back({ rule, &reacher.Query(ruleCopies) });
    }
    return rules;
}

// Every rule must have passed a query for all the targets it is exported for.
inline std::string FindUnsoundRule(Reacher& reacher, const std::vector<Target>& targets,
                                   const std::map<Need, std::vector<size_t>>& groups) {
    for (const auto& [rule, members] : groups) {
        const Reach& reach = reacher.Query(ExpandNeed(rule));
        for (size_t index : members) {
            const Target& target = targets[index];
            if (!target.IsMet(reach)) {
                return target.isGoal ? std::string("the goal") : QualifiedName(target.game, target.check);
            }
        }
    }
    return {};
}

// Rules for all targets, sphere by sphere; rules[i] is the item set target i asks for.
inline std::vector<Need> DeriveRules(Reacher& reacher, const std::vector<Target>& targets, const Playthrough& play,
                                     const std::vector<Need>& needs) {
    const std::vector<size_t> unlocks = UnlockSpheres(targets, play.spheres);
    std::vector<Need> rules(targets.size());
    const ItemList order = ItemsOf(play.order);
    ItemList witness;
    size_t witnessEnd = 0;
    size_t repairs = 0;
    for (size_t sphereIndex = 1; sphereIndex < play.spheres.size(); sphereIndex++) {
        SphereInput sphere;
        std::vector<size_t> members;
        Need protectedNeed;
        for (size_t index = 0; index < targets.size(); index++) {
            if (unlocks[index] == sphereIndex) {
                members.push_back(index);
                sphere.targets.push_back(&targets[index]);
                sphere.needs.push_back(&needs[index]);
                protectedNeed = MaxNeed(std::move(protectedNeed), needs[index]);
            }
        }
        if (members.empty()) {
            continue;
        }
        const auto end = order.begin() + static_cast<std::ptrdiff_t>(play.spheres[sphereIndex].end);
        sphere.prefix.assign(order.begin(), end);
        sphere.newItems.assign(order.begin() + static_cast<std::ptrdiff_t>(witnessEnd), end);
        sphere.previousWitness = std::move(witness);
        witness = FindSphereWitness(reacher, sphere, protectedNeed);
        witnessEnd = play.spheres[sphereIndex].end;
        const std::vector<Need> sphereRules = DeriveSphereRules(reacher, sphere, witness, repairs);
        for (size_t member = 0; member < members.size(); member++) {
            rules[members[member]] = sphereRules[member];
        }
    }
    std::cout << "[fleet-archipelago] " << repairs << " targets needed more than their core" << std::endl;
    return rules;
}

inline nlohmann::json RuleJson(const Need& need) {
    nlohmann::json all = nlohmann::json::array();
    for (const auto& [item, count] : need) {
        all.push_back(
            { { "items", nlohmann::json::array({ QualifiedName(item.first, item.second) }) }, { "count", count } });
    }
    return nlohmann::json::array({ all });
}

inline nlohmann::json HuntRuleJson(int required) {
    const nlohmann::json pieces = { QualifiedName(GAME_OOT, kOotTriforcePiece),
                                    QualifiedName(GAME_MM, kMmTriforcePiece) };
    return nlohmann::json::array({ nlohmann::json::array({ { { "items", pieces }, { "count", required } } }) });
}

inline bool IsLockedByPolicy(const CwPlacedItem& placed, const FactsByName& facts, const std::string& songs) {
    const auto found = facts.find({ placed.itemGame, placed.item });
    const ItemFacts noFacts;
    const ItemFacts& item = found != facts.end() ? found->second : noFacts;
    const bool isSongHeld = item.song && songs != "anywhere";
    const bool isDungeonBound =
        item.category == "smallKey" || item.category == "bossKey" || item.category == "strayFairy";
    return isSongHeld || isDungeonBound || IsDungeonRewardItem(placed.item);
}

inline std::set<std::pair<GameId, std::string>> FixedChecks(const nlohmann::json& fillSpoiler,
                                                            const std::string& ootDump, const std::string& mmDump) {
    std::set<std::pair<GameId, std::string>> fixed;
    const std::pair<GameId, const std::string*> dumps[] = { { GAME_OOT, &ootDump }, { GAME_MM, &mmDump } };
    for (const auto& [game, text] : dumps) {
        const nlohmann::json dump = nlohmann::json::parse(*text, nullptr, false);
        for (const auto& entry :
             dump.is_object() ? dump.value("fixed", nlohmann::json::array()) : nlohmann::json::array()) {
            fixed.insert({ game, entry.value("check", std::string{}) });
        }
    }
    fixed.merge(StartKnownChecks(fillSpoiler));
    return fixed;
}

inline nlohmann::json NameTables(const std::string& ootDump, const std::string& mmDump) {
    nlohmann::json items = nlohmann::json::object();
    nlohmann::json locations = nlohmann::json::object();
    const std::pair<GameId, const std::string*> dumps[] = { { GAME_OOT, &ootDump }, { GAME_MM, &mmDump } };
    for (const auto& [game, text] : dumps) {
        const nlohmann::json dump = nlohmann::json::parse(*text, nullptr, false);
        if (!dump.is_object()) {
            continue;
        }
        for (const auto& check : dump.value("checks", nlohmann::json::array())) {
            const std::string name = QualifiedName(game, check.value("name", std::string{}));
            locations[name] = NameId(name);
        }
        for (const char* section : { "items", "pool" }) {
            for (const auto& item : dump.value(section, nlohmann::json::array())) {
                const std::string name = QualifiedName(game, item.value("name", std::string{}));
                items[name] = NameId(name);
            }
        }
        for (const auto& item : dump.value("fixed", nlohmann::json::array())) {
            const std::string name = QualifiedName(game, item.value("item", std::string{}));
            items[name] = NameId(name);
        }
        for (const auto& junk : dump.value("junkPool", nlohmann::json::array())) {
            const std::string name = QualifiedName(game, junk.get<std::string>());
            items[name] = NameId(name);
        }
    }
    return { { "items", std::move(items) }, { "locations", std::move(locations) } };
}

inline std::string FindIdCollision(const nlohmann::json& table) {
    std::map<int64_t, std::string> owners;
    for (const auto& [name, id] : table.items()) {
        const auto [owner, isNew] = owners.emplace(id.get<int64_t>(), name);
        if (!isNew) {
            return owner->second + " / " + name;
        }
    }
    return {};
}

inline std::string Classify(const CwPlacedItem& placed, const ItemFacts& facts) {
    if (placed.advancement || facts.advancement) {
        return "progression";
    }
    if (placed.item == "Ice Trap" || placed.item == "Knockoff Item") {
        return "trap";
    }
    return placed.major || facts.major ? "useful" : "filler";
}

struct ExportResult {
    nlohmann::json seedData;
    nlohmann::json localMap;
    nlohmann::json names;
    std::string error;
};

inline std::vector<CwPlacedItem> OwnedItems(const std::vector<CwPlacedItem>& progression,
                                            const std::map<ItemKey, std::vector<CwPlacedItem>>& fillerByName,
                                            const std::vector<ItemKey>& names) {
    std::vector<CwPlacedItem> owned = progression;
    for (const ItemKey& name : names) {
        const auto& copies = fillerByName.at(name);
        owned.insert(owned.end(), copies.begin(), copies.end());
    }
    return owned;
}

// The dumps mark some logic items (Skulltula tokens, Triforce pieces) as filler while the fill collects every
// item, so the filler names the fill's reach depends on are promoted to progression.
inline std::vector<ItemKey> PromoteLogicFiller(const ExportInput& input, const std::vector<CwPlacedItem>& locked,
                                               std::vector<CwPlacedItem>& shuffled) {
    std::vector<CwPlacedItem> progression;
    std::map<ItemKey, std::vector<CwPlacedItem>> fillerByName;
    for (const CwPlacedItem& placed : shuffled) {
        if (placed.advancement) {
            progression.push_back(placed);
        } else {
            fillerByName[{ placed.itemGame, placed.item }].push_back(placed);
        }
    }
    std::vector<ItemKey> rest;
    for (const auto& [name, copies] : fillerByName) {
        rest.push_back(name);
    }
    Reacher reacher(input, locked);
    const Reach& full = reacher.Query(ItemsOf(OwnedItems(progression, fillerByName, rest)));
    std::vector<ItemKey> needed;
    const auto reachWith = [&](size_t restCount, const Reach* knownSubset) -> const Reach& {
        std::vector<ItemKey> names = needed;
        names.insert(names.end(), rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(restCount));
        return reacher.Query(ItemsOf(OwnedItems(progression, fillerByName, names)), knownSubset);
    };
    const auto isFull = [&](const Reach& reach) {
        return reach.isGoalMet == full.isGoalMet && reach.oot.Count() == full.oot.Count() &&
               reach.mm.Count() == full.mm.Count();
    };
    // Invariant: needed plus all of rest reaches what every item reaches.
    const Reach* floor = &reachWith(0, nullptr);
    while (!isFull(*floor)) {
        size_t lacking = 0;
        size_t enough = rest.size();
        const Reach* lackingReach = floor;
        while (enough - lacking > 1) {
            const size_t middle = lacking + (enough - lacking) / 2;
            const Reach& reach = reachWith(middle, lackingReach);
            if (isFull(reach)) {
                enough = middle;
            } else {
                lacking = middle;
                lackingReach = &reach;
            }
        }
        needed.push_back(rest[enough - 1]);
        rest.resize(enough - 1);
        floor = &reachWith(0, floor);
    }
    for (CwPlacedItem& placed : shuffled) {
        if (std::find(needed.begin(), needed.end(), ItemKey{ placed.itemGame, placed.item }) != needed.end()) {
            placed.advancement = true;
        }
    }
    std::cout << "[fleet-archipelago] logic filler found after " << reacher.DescribeCost() << std::endl;
    return needed;
}

inline std::string DescribeUnmetGoal(const ExportInput& input, const Reacher& reacher, const Reach& everything) {
    if (!input.goalItem.empty()) {
        return QualifiedName(input.goalItemGame, input.goalItem) + " unobtainable";
    }
    if (input.goal.hunt) {
        return "fewer than " + std::to_string(input.goal.required) + " Triforce pieces obtainable";
    }
    const auto describeBoss = [&](GameId game, const char* boss, const char* check) {
        return std::string(boss) + (reacher.Has(everything, game, check) ? " reachable" : " unreachable");
    };
    const std::string ganon = describeBoss(GAME_OOT, "Ganon", kGanonCheck);
    const std::string majora = describeBoss(GAME_MM, "Majora", kMajoraCheck);
    if (input.mode == "combo") {
        return ganon + ", " + majora;
    }
    return input.mode == "mm" ? majora : ganon;
}

inline ExportResult BuildExport(const ExportInput& input) {
    ExportResult result;
    const nlohmann::json fill = nlohmann::json::parse(input.fillSpoiler, nullptr, false);
    if (!fill.is_object()) {
        result.error = "the fill left no readable placements";
        return result;
    }
    const FactsByName facts = ReadItemFacts(input.ootDump, input.mmDump);
    const auto fixedChecks = FixedChecks(fill, input.ootDump, input.mmDump);
    std::vector<CwPlacedItem> locked;
    std::vector<CwPlacedItem> shuffled;
    for (CwPlacedItem placed : ParseSpoilerPlacements(input.fillSpoiler, input.ootDump, input.mmDump)) {
        placed.advancement =
            placed.advancement || (placed.itemGame == input.goalItemGame && placed.item == input.goalItem);
        const bool isLocked =
            fixedChecks.contains({ placed.checkGame, placed.check }) || IsLockedByPolicy(placed, facts, input.songs);
        (isLocked ? locked : shuffled).push_back(placed);
    }
    for (const auto& [game, item] : PromoteLogicFiller(input, locked, shuffled)) {
        std::cerr << "[Archipelago] logic needs filler item, exported as progression: " << QualifiedName(game, item)
                  << "\n";
    }

    // A check no item set can reach keeps its item; dropping that item can shrink what the rest reach, so repeat.
    std::vector<CwPlacedItem> progression;
    while (true) {
        progression.clear();
        for (const CwPlacedItem& placed : shuffled) {
            if (placed.advancement) {
                progression.push_back(placed);
            }
        }
        Reacher reacher(input, locked);
        const Reach& everything = reacher.Query(ItemsOf(progression));
        const auto unreachable = std::stable_partition(shuffled.begin(), shuffled.end(), [&](const CwPlacedItem& p) {
            return reacher.Has(everything, p.checkGame, p.check);
        });
        if (unreachable == shuffled.end()) {
            if (!everything.isGoalMet) {
                result.error = "the seed's goal cannot be reached with every item (" +
                               DescribeUnmetGoal(input, reacher, everything) + ")";
                return result;
            }
            break;
        }
        locked.insert(locked.end(), unreachable, shuffled.end());
        shuffled.erase(unreachable, shuffled.end());
    }

    Reacher reacher(input, locked);
    std::vector<Target> targets;
    for (const CwPlacedItem& placed : shuffled) {
        targets.push_back({ placed.checkGame, placed.check, reacher.CheckId(placed.checkGame, placed.check), false });
    }
    targets.push_back({ GAME_OOT, {}, 0, true });

    const Playthrough play = PlaythroughOrder(reacher, progression);
    std::cout << "[fleet-archipelago] " << play.spheres.size() << " playthrough spheres found after "
              << reacher.DescribeCost() << std::endl;
    const std::vector<Need> needs = NecessaryItems(reacher, targets, progression, play);
    std::cout << "[fleet-archipelago] necessary items found after " << reacher.DescribeCost() << std::endl;
    const std::vector<Need> rules = DeriveRules(reacher, targets, play, needs);
    std::map<Need, std::vector<size_t>> groups;
    for (size_t index = 0; index < targets.size(); index++) {
        groups[rules[index]].push_back(index);
    }
    std::cout << "[fleet-archipelago] rules for " << groups.size() << " groups derived after " << reacher.DescribeCost()
              << std::endl;
    if (const std::string unsound = FindUnsoundRule(reacher, targets, groups); !unsound.empty()) {
        result.error = "the derived rule for " + unsound + " fails its own reachability check";
        return result;
    }
    std::cout << "[fleet-archipelago] self-check passed for " << groups.size() << " rules after "
              << reacher.DescribeCost() << std::endl;

    nlohmann::json locations = nlohmann::json::array();
    nlohmann::json localLocations = nlohmann::json::object();
    for (size_t index = 0; index + 1 < targets.size(); index++) {
        const std::string name = QualifiedName(targets[index].game, targets[index].check);
        locations.push_back({ { "name", name }, { "rule", RuleJson(rules[index]) } });
        localLocations[name] = { { "game", GameKey(targets[index].game) }, { "check", targets[index].check } };
    }
    std::map<std::string, nlohmann::json> pool;
    nlohmann::json localItems = nlohmann::json::object();
    std::map<std::string, int> fillerCounts;
    for (const CwPlacedItem& placed : shuffled) {
        const std::string name = QualifiedName(placed.itemGame, placed.item);
        const auto found = facts.find({ placed.itemGame, placed.item });
        const ItemFacts itemFacts = found != facts.end() ? found->second : ItemFacts{};
        nlohmann::json& entry = pool[name];
        if (entry.is_null()) {
            entry = { { "name", name }, { "count", 0 }, { "classification", Classify(placed, itemFacts) } };
        }
        entry["count"] = entry["count"].get<int>() + 1;
        localItems[name] = { { "game", GameKey(placed.itemGame) },
                             { "item", placed.item },
                             { "advancement", placed.advancement },
                             { "category", itemFacts.category } };
        if (entry["classification"] == "filler") {
            fillerCounts[name]++;
        }
    }
    nlohmann::json items = nlohmann::json::array();
    for (auto& [name, entry] : pool) {
        items.push_back(std::move(entry));
    }
    const auto commonest = std::max_element(fillerCounts.begin(), fillerCounts.end(),
                                            [](const auto& a, const auto& b) { return a.second < b.second; });
    const std::string filler = commonest != fillerCounts.end()
                                   ? commonest->first
                                   : QualifiedName(input.mmStart ? GAME_MM : GAME_OOT, "Green Rupee");
    const bool isHuntGoal = input.goal.hunt && input.goalItem.empty();
    const nlohmann::json goal = isHuntGoal ? HuntRuleJson(input.goal.required) : RuleJson(rules.back());

    result.names = NameTables(input.ootDump, input.mmDump);
    for (const auto& [name, entry] : localItems.items()) {
        result.names["items"][name] = NameId(name);
    }
    for (const auto& [name, entry] : localLocations.items()) {
        result.names["locations"][name] = NameId(name);
    }
    result.names["items"][filler] = NameId(filler);
    for (const char* table : { "items", "locations" }) {
        if (const std::string clash = FindIdCollision(result.names[table]); !clash.empty()) {
            result.error = "two Archipelago names share an id: " + clash;
            return result;
        }
    }
    result.seedData = { { "format", kExportFormat },   { "exportId", input.exportId },
                        { "mode", input.mode },        { "locations", std::move(locations) },
                        { "items", std::move(items) }, { "goal", goal },
                        { "filler", filler } };
    result.localMap = { { "exportId", input.exportId },
                        { "mode", input.mode },
                        { "locations", std::move(localLocations) },
                        { "items", std::move(localItems) } };
    return result;
}

struct ScoutedItem {
    std::string location;
    int64_t item = 0;
    int player = 0;
    int flags = 0;
};

// Rewrites the fill's placements with the multiworld's choices; items for other players become this mod's keys.
inline nlohmann::json ApplyMultiworld(const nlohmann::json& fillSpoiler, const nlohmann::json& localMap,
                                      const std::vector<ScoutedItem>& scouted, int ownSlot,
                                      const std::map<int64_t, std::string>& ownItemNames, const std::string& mmDump) {
    nlohmann::json spoiler = fillSpoiler;
    const nlohmann::json& locations = localMap.at("locations");
    const nlohmann::json& items = localMap.at("items");
    std::set<std::pair<std::string, std::string>> multiworldChecks;
    for (const auto& [name, location] : locations.items()) {
        multiworldChecks.emplace(location.at("game").get<std::string>(), location.at("check").get<std::string>());
    }
    nlohmann::json foreign = nlohmann::json::array();
    for (const auto& marker : spoiler.value("foreign", nlohmann::json::array())) {
        if (!multiworldChecks.contains({ marker.value("checkGame", ""), marker.value("checkName", "") })) {
            foreign.push_back(marker);
        }
    }
    std::vector<std::string> junkNames;
    const nlohmann::json mm = nlohmann::json::parse(mmDump, nullptr, false);
    for (const auto& junk : mm.is_object() ? mm.value("junkPool", nlohmann::json::array()) : nlohmann::json::array()) {
        junkNames.push_back(junk.get<std::string>());
    }
    std::sort(junkNames.begin(), junkNames.end());
    junkNames.erase(std::unique(junkNames.begin(), junkNames.end()), junkNames.end());
    const uint32_t masterSeed = spoiler.value("masterSeed", 0u);

    for (const ScoutedItem& found : scouted) {
        const auto location = locations.find(found.location);
        if (location == locations.end()) {
            throw std::runtime_error("the multiworld names a location this export lacks: " + found.location);
        }
        const std::string checkGame = location->at("game");
        const std::string check = location->at("check");
        if (found.player != ownSlot) {
            spoiler[checkGame][check] = ForeignKey(found.player, found.item);
            continue;
        }
        const auto name = ownItemNames.find(found.item);
        if (name == ownItemNames.end() || !items.contains(name->second)) {
            throw std::runtime_error("the multiworld placed an item this export lacks at " + found.location);
        }
        const nlohmann::json& item = items.at(name->second);
        const std::string itemGame = item.at("game");
        std::string itemName = item.at("item");
        // MM resolves its junk placeholder at pickup from the MM check, which an OoT check lacks.
        if (checkGame == "oot" && itemGame == "mm" && itemName == kMmJunkName && !junkNames.empty()) {
            CwRng junk((static_cast<uint64_t>(masterSeed) << 32) ^ CwHashName(check) ^ 0x4A554E4BULL);
            itemName = junkNames[junk.below(static_cast<uint32_t>(junkNames.size()))];
        }
        spoiler[checkGame][check] = itemName;
        if (itemGame != checkGame) {
            nlohmann::json marker = { { "checkGame", checkGame },
                                      { "checkName", check },
                                      { "itemGame", itemGame },
                                      { "itemName", itemName },
                                      { "advancement", item.value("advancement", false) } };
            if (!item.value("category", std::string{}).empty()) {
                marker["category"] = item.at("category");
            }
            foreign.push_back(std::move(marker));
        }
    }
    spoiler["foreign"] = std::move(foreign);
    spoiler["ootCount"] = spoiler.value("oot", nlohmann::json::object()).size();
    spoiler["mmCount"] = spoiler.value("mm", nlohmann::json::object()).size();
    return spoiler;
}

} // namespace ComboRando::Archipelago
