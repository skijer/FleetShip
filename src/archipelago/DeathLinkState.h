#pragma once

#include <array>
#include <deque>
#include <string>
#include <utility>

// One incoming death belongs to the active game, never both parked engines.
class DeathLinkState {
  public:
    enum Phase { Alive, Pending, Dead, Reviving };
    enum Action { None, Kill, Report };

    bool Receive(const std::string& source, double time) {
        const auto key = std::make_pair(source, time);
        for (const auto& seen : mSeen) {
            if (seen == key) {
                return false;
            }
        }
        mSeen.push_back(key);
        if (mSeen.size() > 128) {
            mSeen.pop_front();
        }
        mPending = true;
        return true;
    }

    Action Tick(unsigned game, Phase phase, bool canKill) {
        auto& state = mGames.at(game);
        if (phase == Dead) {
            const bool report = !state.dead && !state.remote;
            state.dead = true;
            state.remote = false;
            // A death received while already dead is spent: it must not kill again on respawn.
            mPending = false;
            return report ? Report : None;
        }
        if (phase == Pending) {
            return None;
        }
        state.dead = false;
        state.remote = false;
        if (phase == Alive && canKill && mPending) {
            mPending = false;
            state.remote = true;
            return Kill;
        }
        return None;
    }

  private:
    struct GameState {
        bool dead = false;
        bool remote = false;
    };
    std::array<GameState, 2> mGames{};
    std::deque<std::pair<std::string, double>> mSeen;
    bool mPending = false;
};
