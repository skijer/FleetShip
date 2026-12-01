#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "InventorySnapshot.h"
#include "ShareWalk.h"

// Plays a scripted session the way a player's goes: gifts, checks of the seed, portal crossings and waits. After
// every step it records what both games own by item name, what each received and the session's item record. The
// script and the verdict belong to the tool that launches the run, so one build serves every scenario.
class JourneyWalk {
  public:
    using Gift = std::pair<std::string, std::string>;
    using Items = std::vector<std::pair<std::string, std::string>>;

    struct Host {
        std::function<nlohmann::json(const std::string& game, const std::string& op, const nlohmann::json& input)>
            request;
        std::function<void(const std::string& from, const std::string& to)> travel;
        std::function<bool(const std::vector<Gift>& gifts)> give;
        std::function<nlohmann::json(const std::string& game)> deliveries;
        std::function<Items(const std::string& game)> items;
        std::function<nlohmann::json()> record;
        std::function<void()> reset;
        InventorySnapshot::Settings settings;
    };

    JourneyWalk(const nlohmann::json& script, nlohmann::json seed, nlohmann::json baseline,
                const std::filesystem::path& logPath, Host host)
        : mSteps(script.value("steps", nlohmann::json::array())), mSeed(std::move(seed)),
          mBaseline(std::move(baseline)), mLog(logPath), mHost(std::move(host)), mSnapshot(mHost.settings) {
        nlohmann::json labels = nlohmann::json::object();
        for (const char* game : { "oot", "mm" }) {
            for (const auto& [name, label] : mHost.items(game)) {
                mItems[game].push_back(name);
                labels[game][name] = label;
            }
        }
        Write({ { "journey", mSteps.size() }, { "labels", labels } });
        std::cout << "[fleet] journey walk: " << mSteps.size() << " steps into " << logPath.string() << std::endl;
    }

    bool IsFinished() const {
        return mStep == mSteps.size();
    }

    int Failures() const {
        return mFailures;
    }

    void Advance(const std::string& active) {
        if (mIsHolding || IsFinished()) {
            return;
        }
        switch (mPhase) {
            case Phase::Begin:
                BeginStep(active);
                break;
            case Phase::Settle:
                SettleStep(active);
                break;
            case Phase::Observe:
                ObserveStep(active);
                break;
            default:
                Fail("unknown phase");
                mStep = mSteps.size();
                break;
        }
    }

  private:
    enum class Phase { Begin, Settle, Observe };

    static constexpr int kSettleFrames = 120;
    static constexpr int kArrivalFrames = 300;
    static constexpr int kTimeoutFrames = 3600;
    static constexpr int kSnapshotFrames = 120;
    static constexpr const char* kPortal = "market";

    void Write(const nlohmann::json& line) {
        mLog << line.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << std::endl;
    }

    void Fail(const std::string& problem) {
        mFailures++;
        mRecord["problems"].push_back(problem);
        std::cout << "[fleet] journey walk FAIL step " << mStep + 1 << ": " << problem << std::endl;
    }

    static std::string OtherGame(const std::string& game) {
        return game == "oot" ? "mm" : "oot";
    }

    bool IsReady(const std::string& game) {
        const nlohmann::json status = mHost.request(game, "TestStatus", nlohmann::json::object());
        return status.value("playing", false) && !status.value("transitioning", true);
    }

    nlohmann::json ListReceived(const std::string& game) {
        return mHost.request(game, "RuntimeStatus", nlohmann::json::object()).value("received", nlohmann::json());
    }

    std::vector<std::string> ListUnreceived(const std::string& game) {
        const nlohmann::json received = ListReceived(game);
        std::vector<std::string> unreceived;
        for (const auto& delivery : mHost.deliveries(game)) {
            const std::string id = delivery.value("id", std::string{});
            if (!received.is_array() || std::find(received.begin(), received.end(), id) == received.end()) {
                unreceived.push_back(id);
            }
        }
        return unreceived;
    }

    std::vector<ShareWalk::Expectation> ListGiftChoices(const std::string& game, bool shared) const {
        const std::vector<std::string>& own = mItems.at(game);
        const std::vector<std::string>& twins = mItems.at(OtherGame(game));
        std::vector<ShareWalk::Expectation> choices;
        for (ShareWalk::Expectation& choice : ShareWalk::ListExpectations(game, mSeed, mBaseline)) {
            const bool isInBoth = std::find(own.begin(), own.end(), choice.item) != own.end() &&
                                  std::find(twins.begin(), twins.end(), choice.twin) != twins.end();
            if (choice.shared == shared && isInBoth) {
                choices.push_back(std::move(choice));
            }
        }
        return choices;
    }

    // "pick" takes the seed's own shared and unshared items in order, so a script suits any seed and option set.
    std::vector<ShareWalk::Expectation> ResolveGifts(const nlohmann::json& step) const {
        const std::string game = step.value("game", "oot");
        std::vector<ShareWalk::Expectation> gifts;
        for (const auto& name : step.value("items", nlohmann::json::array())) {
            gifts.push_back({ name.get<std::string>(), "", "", false, "" });
        }
        const nlohmann::json pick = step.value("pick", nlohmann::json::object());
        const size_t skip = pick.value("skip", size_t{ 0 });
        for (const auto& [kind, shared] : { std::pair{ "shared", true }, std::pair{ "unshared", false } }) {
            const std::vector<ShareWalk::Expectation> choices = ListGiftChoices(game, shared);
            const size_t end = std::min(choices.size(), skip + pick.value(kind, size_t{ 0 }));
            for (size_t index = skip; index < end; index++) {
                gifts.push_back(choices[index]);
            }
        }
        return gifts;
    }

    void GiveGifts(const nlohmann::json& step) {
        const std::string game = step.value("game", "oot");
        std::vector<Gift> gifts;
        for (const ShareWalk::Expectation& gift : ResolveGifts(step)) {
            gifts.emplace_back(game, gift.item);
            mRecord["gifts"].push_back({ { "item", gift.item },
                                         { "twin", gift.twin },
                                         { "shared", gift.shared },
                                         { "tier", gift.tierKey },
                                         { "key", gift.key } });
        }
        mRecord["given"] = !gifts.empty() && mHost.give(gifts);
        if (!mRecord["given"].get<bool>()) {
            Fail("the gifts were refused");
        }
    }

    void CollectChecks(const nlohmann::json& step, const std::string& active) {
        const std::string game = step.value("game", "oot");
        if (game != active) {
            Fail("checks are collected in the active game, which is " + active);
            return;
        }
        size_t skip = step.value("skip", size_t{ 0 });
        size_t left = step.value("count", size_t{ 1 });
        for (const auto& foreign : mSeed.value("foreign", nlohmann::json::array())) {
            const bool isCrossing = foreign.value("checkGame", "") == game && foreign.value("itemGame", "") != game;
            if (left == 0 || !isCrossing || foreign.value("trap", false)) {
                continue;
            }
            if (skip > 0) {
                skip--;
                continue;
            }
            const std::string check = foreign.value("checkName", "");
            const nlohmann::json answer = mHost.request(game, "RuntimeCollectCheck", { { "check", check } });
            mRecord["checks"].push_back({ { "check", check },
                                          { "item", foreign.value("itemName", "") },
                                          { "itemGame", foreign.value("itemGame", "") },
                                          { "collected", answer.value("collected", false) } });
            left--;
        }
        if (left > 0) {
            Fail("the seed has too few crossing checks in " + game);
        }
    }

    void StartTravel(const nlohmann::json& step, const std::string& active) {
        const std::string target = step.value("to", OtherGame(active));
        if (target == active) {
            return;
        }
        if (step.value("via", "portal") == "portal") {
            mHost.request(active, "TestTravel", { { "mode", "passage" }, { "passage", kPortal } });
        } else {
            mHost.travel(active, target);
        }
    }

    // The player's own save, the one Fleet commits: OoT's pause menu, MM's owl statue or Song of Time.
    void StartSave(const nlohmann::json& step, const std::string& active) {
        const nlohmann::json input =
            step.contains("mode") ? nlohmann::json{ { "mode", step.at("mode") } } : nlohmann::json::object();
        mHost.request(active, "TestSave", input);
    }

    bool HasSaved(const std::string& active) {
        const std::string save = mHost.request(active, "TestStatus", nlohmann::json::object()).value("save", "");
        if (save.rfind("refused", 0) == 0 && !mRecord.contains("problems")) {
            Fail("the save was " + save);
        }
        return save != "queued";
    }

    void BeginStep(const std::string& active) {
        if (!IsReady(active)) {
            return;
        }
        const nlohmann::json& step = mSteps[mStep];
        const std::string action = step.value("do", "");
        mRecord = { { "step", mStep + 1 }, { "do", action }, { "from", active } };
        if (step.contains("label")) {
            mRecord["label"] = step.at("label");
        }
        if (action == "give") {
            GiveGifts(step);
        } else if (action == "collect") {
            CollectChecks(step, active);
        } else if (action == "travel") {
            StartTravel(step, active);
        } else if (action == "save") {
            StartSave(step, active);
        } else if (action == "reset") {
            mHost.reset();
        } else if (action != "wait" && action != "observe" && action != "hold") {
            Fail("unknown step " + action);
        }
        mPhase = Phase::Settle;
        mFrames = 0;
    }

    bool HasSettled(const nlohmann::json& step, const std::string& active) {
        const std::string action = step.value("do", "");
        if (action == "wait") {
            return mFrames >= step.value("frames", kSettleFrames);
        }
        if (action == "observe" || action == "hold" || !step.value("settle", true)) {
            return true;
        }
        if (action == "save" && !HasSaved(active)) {
            return false;
        }
        const bool isTravel = action == "travel";
        if (isTravel && active != step.value("to", OtherGame(mRecord.value("from", active)))) {
            return false;
        }
        return mFrames >= (isTravel ? kArrivalFrames : kSettleFrames) && IsReady(active) &&
               ListUnreceived(active).empty();
    }

    void SettleStep(const std::string& active) {
        const bool hasTimedOut = ++mFrames > kTimeoutFrames;
        if (!hasTimedOut && !HasSettled(mSteps[mStep], active)) {
            return;
        }
        if (hasTimedOut) {
            Fail("never settled in " + active);
        }
        mPhase = Phase::Observe;
        mFrames = 0;
    }

    nlohmann::json DescribeGame(const std::string& game) {
        const nlohmann::json status = mHost.request(game, "RuntimeStatus", nlohmann::json::object());
        return { { "owned", mHost.request(game, "TestOwns", { { "items", mItems.at(game) } })
                                .value("owned", nlohmann::json::object()) },
                 { "tiers", status.value("sharedTiers", nlohmann::json::object()) },
                 { "received", status.value("received", nlohmann::json::array()) },
                 { "scene", status.value("scene", -1) },
                 { "deliveries", mHost.deliveries(game) } };
    }

    void ObserveStep(const std::string& active) {
        const bool isAnswerOverdue = ++mFrames > kSnapshotFrames;
        const std::optional<nlohmann::json> snapshot = isAnswerOverdue ? std::nullopt : mSnapshot.Take(active);
        if (!snapshot && !isAnswerOverdue) {
            return;
        }
        if (isAnswerOverdue) {
            mSnapshot.Clear(active);
            Fail("no inventory snapshot from " + active + " (is the test mod installed?)");
        }
        mRecord["active"] = active;
        mRecord["snapshot"] = snapshot.value_or(nlohmann::json());
        mRecord["record"] = mHost.record();
        for (const char* game : { "oot", "mm" }) {
            mRecord[game] = DescribeGame(game);
        }
        Write(mRecord);
        FinishStep();
    }

    void FinishStep() {
        if (mSteps[mStep].value("do", "") == "hold") {
            mIsHolding = true;
            std::cout << "[fleet] journey walk holding at step " << mStep + 1 << std::endl;
            return;
        }
        mStep++;
        mPhase = Phase::Begin;
        mFrames = 0;
    }

    nlohmann::json mSteps;
    nlohmann::json mSeed;
    nlohmann::json mBaseline;
    std::ofstream mLog;
    Host mHost;
    InventorySnapshot mSnapshot;
    std::map<std::string, std::vector<std::string>> mItems;
    nlohmann::json mRecord = nlohmann::json::object();
    Phase mPhase = Phase::Begin;
    size_t mStep = 0;
    int mFrames = 0;
    int mFailures = 0;
    bool mIsHolding = false;
};
