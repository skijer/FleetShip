#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

// The files behind Fleet's save list: slots.json names one run per slot, and a run holds a seed and its session.
namespace SlotFiles {

using Json = nlohmann::json;
using Path = std::filesystem::path;

constexpr int kSlotCount = 3;
constexpr size_t kRunDepth = 3;
constexpr const char* kErasedMarker = "erased";
constexpr const char* kCommitted = "committed";
constexpr const char* kItemRecord = "obtained.json";

inline std::string SlotFolder(int slot) {
    return "slot" + std::to_string(slot);
}

inline std::string SaveFolder(const std::string& game) {
    return game == "oot" ? "Save" : "saves";
}

inline std::string SaveFileName(const std::string& game, int slot, bool isBackup) {
    return "file" + std::to_string(slot + 1) + (isBackup ? "backup" : "") + (game == "oot" ? ".sav" : ".json");
}

inline bool Exists(const Path& path) {
    std::error_code ignored;
    return std::filesystem::exists(path, ignored);
}

inline bool IsInside(const Path& folder, const Path& path) {
    const Path relative = path.lexically_normal().lexically_relative(folder.lexically_normal());
    return !relative.empty() && relative.begin()->string() != ".." && !relative.is_absolute();
}

inline std::vector<std::string> SplitStoredPath(const std::string& stored) {
    std::vector<std::string> parts;
    std::string part;
    for (const char character : stored) {
        if (character != '/' && character != '\\') {
            part += character;
            continue;
        }
        if (!part.empty()) {
            parts.push_back(std::move(part));
        }
        part.clear();
    }
    if (!part.empty()) {
        parts.push_back(std::move(part));
    }
    return parts;
}

// A save list written before the Fleet folder moved, or on another system, still ends in slotN/<run>/<name>.
inline Path RelocatePath(const Path& root, const std::string& stored) {
    const Path original = stored;
    const std::vector<std::string> parts = SplitStoredPath(stored);
    if (Exists(original) || parts.size() < kRunDepth) {
        return original;
    }
    Path moved = root;
    for (size_t index = parts.size() - kRunDepth; index < parts.size(); index++) {
        moved /= parts[index];
    }
    return Exists(moved) ? moved : original;
}

inline Json RelocateSlots(const Path& root, Json slots) {
    for (auto& [slot, entry] : slots.items()) {
        for (const char* key : { "seed", "session" }) {
            entry[key] = RelocatePath(root, entry.at(key).get<std::string>()).string();
        }
    }
    return slots;
}

inline Json ReadSlots(const Path& file) {
    const Json slots = Json::parse(std::ifstream(file), nullptr, false);
    if (!slots.is_object()) {
        throw std::runtime_error("Could not read the save list. Your files have been preserved.");
    }
    for (const auto& [slot, entry] : slots.items()) {
        const bool isSlot = slot == "0" || slot == "1" || slot == "2";
        if (!isSlot || !entry.is_object() || !entry.value("seed", Json()).is_string() ||
            !entry.value("session", Json()).is_string()) {
            throw std::runtime_error("The save list contains an invalid entry. Your files have been preserved.");
        }
    }
    return slots;
}

inline void RenumberSaves(const Path& slotFolder, int from, int to) {
    for (const char* game : { "oot", "mm" }) {
        const Path folder = slotFolder / game / SaveFolder(game);
        for (const bool isBackup : { false, true }) {
            const Path oldFile = folder / SaveFileName(game, from, isBackup);
            if (Exists(oldFile)) {
                std::filesystem::rename(oldFile, folder / SaveFileName(game, to, isBackup));
            }
        }
    }
}

inline void CopySnapshot(const Path& snapshot, const Path& target) {
    std::filesystem::create_directories(target);
    for (const char* game : { "oot", "mm" }) {
        if (Exists(snapshot / game)) {
            std::filesystem::copy(snapshot / game, target / game, std::filesystem::copy_options::recursive);
        }
    }
    if (Exists(snapshot / kItemRecord)) {
        std::filesystem::copy_file(snapshot / kItemRecord, target / kItemRecord);
    }
}

// Opening a slot restores its committed snapshot over its working saves, so the copy gets the same state as both.
inline void CopySlot(const Path& sourceSlot, const Path& targetSlot, int from, int to) {
    const Path committed = sourceSlot / kCommitted;
    const Path snapshot = std::filesystem::is_directory(committed) ? committed : sourceSlot;
    for (const Path& target : { targetSlot, targetSlot / kCommitted }) {
        CopySnapshot(snapshot, target);
        RenumberSaves(target, from, to);
    }
}

inline void MarkRunErased(const Path& run) {
    std::ofstream(run / kErasedMarker) << "This slot was erased in Fleet's file select.\n";
}

inline bool IsRunOf(const Path& root, const Path& run) {
    const Path relative = run.lexically_normal().lexically_relative(root.lexically_normal());
    return IsInside(root, run) && std::distance(relative.begin(), relative.end()) == 2;
}

// Empty when the list cannot vouch for every run it names: an unresolved entry may be a run that only moved.
inline std::set<Path> FindListedRuns(const Path& root, const Json& slots) {
    std::set<Path> listed;
    if (!slots.is_object() || slots.empty()) {
        return {};
    }
    for (const auto& [slot, entry] : slots.items()) {
        const Path seed = Path(entry.at("seed").get<std::string>()).lexically_normal();
        const Path session = Path(entry.at("session").get<std::string>()).lexically_normal();
        const bool isResolved = Exists(seed) && seed.parent_path() == session.parent_path();
        if (!isResolved || !IsRunOf(root, seed.parent_path())) {
            return {};
        }
        listed.insert(seed.parent_path());
    }
    return listed;
}

// Only an erased slot's run or one that never held a session is known to be unused: any other may hold saves.
inline bool IsRunDiscarded(const Path& run, std::filesystem::file_time_type cutoff) {
    std::error_code error;
    const Path marker = run / kErasedMarker;
    const bool isErased = Exists(marker);
    if (!isErased && Exists(run / "session")) {
        return false;
    }
    const auto discardedAt = std::filesystem::last_write_time(isErased ? marker : run, error);
    return !error && discardedAt < cutoff;
}

inline std::vector<Path> FindOrphanRuns(const Path& root, const Json& slots, std::filesystem::file_time_type cutoff) {
    std::vector<Path> orphans;
    const std::set<Path> listed = FindListedRuns(root, slots);
    if (listed.empty()) {
        return orphans;
    }
    for (int slot = 0; slot < kSlotCount; slot++) {
        std::error_code error;
        auto run = std::filesystem::directory_iterator(root / SlotFolder(slot), error);
        for (; !error && run != std::filesystem::directory_iterator(); run.increment(error)) {
            std::error_code runError;
            const Path folder = run->path().lexically_normal();
            if (run->is_directory(runError) && !listed.contains(folder) && IsRunDiscarded(folder, cutoff)) {
                orphans.push_back(folder);
            }
        }
    }
    return orphans;
}

} // namespace SlotFiles
