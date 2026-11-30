#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>
#include <ship/config/ConsoleVariable.h>

// Asks the test mod of a running game for its inventory: a request serial goes up, the mod answers it with the
// save state a game switch must leave alone. Only the active game answers, since a parked one runs no frames.
class InventorySnapshot {
  public:
    using Settings = std::function<std::shared_ptr<Ship::ConsoleVariable>(const std::string& game)>;

    explicit InventorySnapshot(Settings settings) : mSettings(std::move(settings)) {
    }

    // The request goes first, or the mod would answer it again; a snapshot left behind is saved with the settings.
    void Clear(const std::string& game) {
        const auto settings = mSettings(game);
        for (const char* name : { kRequest, kJson, kAnswer }) {
            settings->ClearVariable(name);
        }
        mSerial = 0;
    }

    // Empty until the mod has answered this request; call it every frame until it returns the snapshot.
    std::optional<nlohmann::json> Take(const std::string& game) {
        const auto settings = mSettings(game);
        if (mSerial == 0) {
            mSerial = settings->GetInteger(kAnswer, 0) + 1;
            settings->SetInteger(kRequest, mSerial);
            return std::nullopt;
        }
        if (settings->GetInteger(kAnswer, 0) != mSerial) {
            return std::nullopt;
        }
        nlohmann::json snapshot = nlohmann::json::parse(settings->GetString(kJson, "{}"), nullptr, false);
        Clear(game);
        return snapshot;
    }

    static bool IsReadable(const nlohmann::json& snapshot) {
        return snapshot.is_object() && !snapshot.contains("error");
    }

  private:
    static constexpr const char* kRequest = "gMods.Tests.Snapshot.Request";
    static constexpr const char* kAnswer = "gMods.Tests.Snapshot.Answer";
    static constexpr const char* kJson = "gMods.Tests.Snapshot.Json";

    Settings mSettings;
    int32_t mSerial = 0;
};
