#include "DeathLinkState.h"

#include <iostream>
#include <stdexcept>

using DeathLink = DeathLinkState;

constexpr unsigned kOot = 0;
constexpr unsigned kMm = 1;

static void Require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

static void CheckLocalDeathsReportOncePerLife() {
    DeathLink deathLink;
    Require(deathLink.Tick(kOot, DeathLink::Alive, true) == DeathLink::None, "an alive Link reported a death");
    Require(deathLink.Tick(kOot, DeathLink::Dead, false) == DeathLink::Report, "a local death was not reported");
    Require(deathLink.Tick(kOot, DeathLink::Dead, false) == DeathLink::None, "one game over reported twice");
    Require(deathLink.Tick(kOot, DeathLink::Alive, true) == DeathLink::None, "respawning reported a death");
    Require(deathLink.Tick(kOot, DeathLink::Dead, false) == DeathLink::Report, "the next life's death was lost");
}

static void CheckRemoteDeathKillsTheActiveGameOnly() {
    DeathLink deathLink;
    Require(deathLink.Receive("Other player", 100), "a remote death was refused");
    Require(!deathLink.Receive("Other player", 100), "a duplicate packet was accepted");
    Require(deathLink.Tick(kOot, DeathLink::Alive, false) == DeathLink::None, "killed while killing is unsafe");
    Require(deathLink.Tick(kMm, DeathLink::Alive, true) == DeathLink::Kill, "the waiting death never killed");
    Require(deathLink.Tick(kMm, DeathLink::Pending, false) == DeathLink::None, "a pending death acted");
    Require(deathLink.Tick(kMm, DeathLink::Dead, false) == DeathLink::None, "a remote death was echoed");
    Require(deathLink.Tick(kMm, DeathLink::Alive, true) == DeathLink::None, "one remote death killed twice");
}

static void CheckFairyAbsorbsARemoteDeath() {
    DeathLink deathLink;
    Require(deathLink.Receive("Other player", 101), "a remote death was refused");
    Require(deathLink.Tick(kOot, DeathLink::Alive, true) == DeathLink::Kill, "the remote death never killed");
    Require(deathLink.Tick(kOot, DeathLink::Reviving, false) == DeathLink::None, "a fairy revival reported");
    Require(deathLink.Tick(kOot, DeathLink::Alive, true) == DeathLink::None, "the fairy did not absorb the death");
}

static void CheckDeathWhileDeadIsDropped() {
    DeathLink deathLink;
    Require(deathLink.Tick(kOot, DeathLink::Dead, false) == DeathLink::Report, "a local death was not reported");
    Require(deathLink.Receive("Other player", 102), "a remote death was refused");
    Require(deathLink.Tick(kOot, DeathLink::Dead, false) == DeathLink::None, "a game over acted twice");
    Require(deathLink.Tick(kOot, DeathLink::Alive, true) == DeathLink::None, "a death received while dead killed");
}

int main() {
    try {
        CheckLocalDeathsReportOncePerLife();
        CheckRemoteDeathKillsTheActiveGameOnly();
        CheckFairyAbsorbsARemoteDeath();
        CheckDeathWhileDeadIsDropped();
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << "\n";
        return 1;
    }
    std::cout << "DeathLink state tests passed\n";
    return 0;
}
