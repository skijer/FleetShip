#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>
#include <ship/config/ConsoleVariable.h>

#include "FrameCapture.h"

// Drives the test mod's Item Text tester: it shows every custom item's get-item and C-up textbox box by box, this
// walk photographs each box, and the run ends in a gallery (index.html) beside the tester's line-width report.
class ItemTextWalk {
  public:
    struct Setting {
        std::string name;
        int32_t value;
    };

    struct Host {
        std::string game;
        std::shared_ptr<Ship::ConsoleVariable> settings;
        std::vector<Setting> forcedSettings;
        std::function<nlohmann::json(const std::string& game, const std::string& op, const nlohmann::json& input)>
            request;
        std::function<void(const std::string& from, const std::string& to)> travel;
        std::function<std::optional<FrameCapture::Frame>()> grab;
    };

    ItemTextWalk(std::filesystem::path folder, Host host) : mFolder(std::move(folder)), mHost(std::move(host)) {
        std::filesystem::remove_all(mFolder);
        std::filesystem::create_directories(mFolder / "boxes");
        mLog.open(mFolder / "boxes.jsonl");
        std::cout << "[fleet] item text walk into " << mFolder.string() << std::endl;
    }

    bool IsFinished() const {
        return mStep == Step::Finished;
    }

    int Failures() const {
        return mFailures;
    }

    void Advance(const std::string& active) {
        if (active != mHost.game) {
            if (mStep != Step::Finished) {
                mHost.travel(active, mHost.game);
            }
            return;
        }
        switch (mStep) {
            case Step::Start:
                Start();
                break;
            case Step::Watch:
                Watch();
                break;
            case Step::Finished:
            default:
                break;
        }
    }

  private:
    enum class Step { Start, Watch, Finished };

    struct Box {
        std::string key;
        std::string kind;
        std::string category;
        std::string summary;
        int box = 0;
        int boxes = 0;
        bool isIssue = false;
        std::string image;
    };

    static constexpr const char* kTesterSettings = "gMods.ItemTextTester.Auto";
    static constexpr const char* kRequest = "gMods.ItemTextTester.Auto.Request";
    static constexpr const char* kDriven = "gMods.ItemTextTester.Auto.Driven";
    static constexpr const char* kState = "gMods.ItemTextTester.Auto.State";
    static constexpr const char* kRelease = "gMods.ItemTextTester.Auto.Release";
    static constexpr const char* kReport = "gMods.ItemTextTester.Auto.Report";
    static constexpr int kStartTimeoutFrames = 600;
    // A sweep that publishes nothing new for this long has hung on some textbox.
    static constexpr int kStallFrames = 20000;
    // Photographed this many presented frames after the tester reports the box printed, so the frame shows it whole.
    static constexpr int kCaptureDelayFrames = 20;
    // The window can stop redrawing for a while; animated scenery proves a frame is new once the grab keeps changing.
    static constexpr int kFreshFrames = 4;
    static constexpr int kFreshTimeoutFrames = 1200;

    std::string ReadString(const char* name) const {
        return mHost.settings->GetString((std::string(kTesterSettings) + "." + name).c_str(), "");
    }

    int ReadInteger(const char* name) const {
        return mHost.settings->GetInteger((std::string(kTesterSettings) + "." + name).c_str(), 0);
    }

    void ForceSettings() {
        for (const Setting& setting : mHost.forcedSettings) {
            const char* name = setting.name.c_str();
            const bool isSet = mHost.settings->Get(name) != nullptr;
            mPreviousSettings.push_back(isSet ? std::optional<int32_t>(mHost.settings->GetInteger(name, 0))
                                              : std::nullopt);
            mHost.settings->SetInteger(name, setting.value);
        }
    }

    void RestoreSettings() {
        for (size_t i = 0; i < mHost.forcedSettings.size(); ++i) {
            const char* name = mHost.forcedSettings[i].name.c_str();
            if (mPreviousSettings[i]) {
                mHost.settings->SetInteger(name, *mPreviousSettings[i]);
            } else {
                mHost.settings->ClearVariable(name);
            }
        }
        mHost.settings->ClearBlock(kTesterSettings);
    }

    void Start() {
        ForceSettings();
        mHost.request(mHost.game, "TestTurbo", { { "on", true } });
        mHost.settings->SetInteger(kDriven, 1);
        mHost.settings->SetInteger(kRelease, 0);
        mHost.settings->SetString(kState, "");
        mHost.settings->SetString(kRequest, "all");
        mWaitedFrames = 0;
        mStep = Step::Watch;
    }

    bool IsRequestTaken() const {
        return std::string(mHost.settings->GetString(kRequest, "")).empty();
    }

    void Watch() {
        ++mWaitedFrames;
        if (!IsRequestTaken()) {
            if (mWaitedFrames > kStartTimeoutFrames) {
                Fail("the Item Text tester never took the request: is the test mod installed and enabled?");
            }
            return;
        }
        const std::string state = mHost.settings->GetString(kState, "");
        const bool isBoxShown = state == "box" && mHost.settings->GetInteger(kRelease, 0) == 0;
        if (!isBoxShown) {
            RestartFreshness();
        }
        if (isBoxShown && ++mShownFrames > kCaptureDelayFrames) {
            if (!IsFrameFresh() && mShownFrames < kFreshTimeoutFrames) {
                return;
            }
            CaptureBox();
            mHost.settings->SetInteger(kRelease, 1);
            RestartFreshness();
            mWaitedFrames = 0;
        } else if (state == "done") {
            Finish();
        } else if (state == "blocked" || state == "unknown" || state == "stopped") {
            Fail("the tester ended the sweep as " + state);
        } else if (mWaitedFrames > kStallFrames) {
            Fail("the sweep stalled with state '" + state + "'");
        }
    }

    void RestartFreshness() {
        mShownFrames = 0;
        mFreshFrames = 0;
        mFrame.reset();
    }

    bool IsFrameFresh() {
        std::optional<FrameCapture::Frame> frame = mHost.grab();
        if (frame && mFrame && frame->rgb != mFrame->rgb) {
            ++mFreshFrames;
        }
        mFrame = std::move(frame);
        return mFreshFrames >= kFreshFrames;
    }

    std::string NameImage(const Box& box) const {
        std::string safeKey = box.key;
        for (char& character : safeKey) {
            const bool isSafe = std::isalnum(static_cast<unsigned char>(character)) || character == '-';
            character = isSafe ? character : '_';
        }
        std::ostringstream name;
        name << std::setw(4) << std::setfill('0') << mBoxes.size() << "_" << safeKey << "_" << box.kind << "_"
             << box.box << ".bmp";
        return name.str();
    }

    void CaptureBox() {
        Box box = { ReadString("Key"),  ReadString("Kind"),   ReadString("Category"),   ReadString("Summary"),
                    ReadInteger("Box"), ReadInteger("Boxes"), ReadInteger("Issue") != 0 };
        const bool isFresh = mFreshFrames >= kFreshFrames;
        if (isFresh && mFrame && WriteBitmap(mFolder / "boxes" / NameImage(box), *mFrame)) {
            box.image = "boxes/" + NameImage(box);
        }
        if ((box.isIssue && box.box == 0) || box.image.empty()) {
            ++mFailures;
        }
        mLog << nlohmann::json{ { "key", box.key },         { "kind", box.kind },  { "category", box.category },
                                { "summary", box.summary }, { "box", box.box },    { "boxes", box.boxes },
                                { "issue", box.isIssue },   { "image", box.image } }
                    .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)
             << std::endl;
        mBoxes.push_back(std::move(box));
    }

    // Bottom-up rows of BGR, each padded to four bytes: the layout every browser shows without a decoder.
    static bool WriteBitmap(const std::filesystem::path& path, const FrameCapture::Frame& frame) {
        const uint32_t rowSize = (frame.width * 3 + 3) & ~3u;
        const uint32_t pixelBytes = rowSize * frame.height;
        std::ofstream file(path, std::ios::binary);
        const auto put16 = [&file](uint16_t value) { file.write(reinterpret_cast<const char*>(&value), 2); };
        const auto put32 = [&file](uint32_t value) { file.write(reinterpret_cast<const char*>(&value), 4); };
        file.write("BM", 2);
        put32(54 + pixelBytes);
        put32(0);
        put32(54);
        put32(40);
        put32(frame.width);
        put32(frame.height);
        put16(1);
        put16(24);
        put32(0);
        put32(pixelBytes);
        put32(2835);
        put32(2835);
        put32(0);
        put32(0);
        std::vector<char> row(rowSize, 0);
        for (uint32_t y = frame.height; y-- > 0;) {
            for (uint32_t x = 0; x < frame.width; ++x) {
                const size_t source = (static_cast<size_t>(y) * frame.width + x) * 3;
                row[x * 3 + 0] = frame.rgb[source + 2];
                row[x * 3 + 1] = frame.rgb[source + 1];
                row[x * 3 + 2] = frame.rgb[source + 0];
            }
            file.write(row.data(), rowSize);
        }
        return file.good();
    }

    static std::string Escape(const std::string& text) {
        std::string escaped;
        for (const char character : text) {
            switch (character) {
                case '<':
                    escaped += "&lt;";
                    break;
                case '>':
                    escaped += "&gt;";
                    break;
                case '&':
                    escaped += "&amp;";
                    break;
                case '"':
                    escaped += "&quot;";
                    break;
                default:
                    escaped += character;
                    break;
            }
        }
        return escaped;
    }

    void WriteBoxCard(std::ofstream& page, const Box& first, size_t end, size_t index) const {
        page << "<section class=\"card" << (first.isIssue ? " issue" : "") << "\" data-category=\""
             << Escape(first.category) << "\"><h2>" << Escape(first.key) << " <small>"
             << (first.kind == "get" ? "Get item" : "C-up") << " &middot; " << Escape(first.category)
             << "</small></h2><p>" << Escape(first.summary) << "</p><div class=\"boxes\">";
        for (size_t i = index; i < end; ++i) {
            page << "<figure><img loading=\"lazy\" src=\"" << Escape(mBoxes[i].image) << "\"><figcaption>box "
                 << mBoxes[i].box + 1 << "/" << mBoxes[i].boxes << "</figcaption></figure>";
        }
        page << "</div></section>\n";
    }

    void WriteGallery() const {
        std::ofstream page(mFolder / "index.html");
        page << "<!DOCTYPE html><meta charset=\"utf-8\"><title>Item textboxes</title><style>"
                "body{font:14px system-ui;background:#16181d;color:#e6e6e6;margin:24px}"
                ".card{background:#22252c;border-radius:8px;padding:12px 16px;margin:12px 0}"
                ".card.issue{outline:2px solid #e05050}h2{font-size:15px;margin:0 0 4px}small{color:#9aa}"
                ".boxes{display:flex;flex-wrap:wrap;gap:8px}figure{margin:0}img{width:480px;image-rendering:pixelated}"
                "figcaption{color:#9aa;font-size:12px}nav button{margin-right:6px}</style>"
                "<h1>Custom item textboxes</h1><p>"
             << mFailures << " textboxes flagged (red outline). Line widths and lines per box: "
             << "<a href=\"item_text_report.md\">item_text_report.md</a>.</p>"
             << "<nav><button onclick=\"show('')\">All</button><button onclick=\"show('issue')\">Issues only</button>"
                "</nav><script>function show(f){for(const c of document.querySelectorAll('.card'))"
                "c.hidden=f&&!c.classList.contains(f);}</script>\n";
        for (size_t index = 0; index < mBoxes.size();) {
            size_t end = index + 1;
            while (end < mBoxes.size() && mBoxes[end].box != 0) {
                ++end;
            }
            WriteBoxCard(page, mBoxes[index], end, index);
            index = end;
        }
    }

    void CopyReport() const {
        const std::filesystem::path report = mHost.settings->GetString(kReport, "");
        std::error_code error;
        if (!report.empty()) {
            std::filesystem::copy_file(report, mFolder / "item_text_report.md",
                                       std::filesystem::copy_options::overwrite_existing, error);
        }
    }

    void Finish() {
        CopyReport();
        WriteGallery();
        End();
        std::cout << "[fleet] item text walk: " << mBoxes.size() << " boxes photographed, " << mFailures
                  << " textboxes flagged; gallery " << (mFolder / "index.html").string() << std::endl;
    }

    void Fail(const std::string& reason) {
        std::cout << "[fleet] item text walk failed: " << reason << std::endl;
        ++mFailures;
        WriteGallery();
        End();
    }

    void End() {
        mHost.request(mHost.game, "TestTurbo", { { "on", false } });
        RestoreSettings();
        mStep = Step::Finished;
    }

    std::filesystem::path mFolder;
    Host mHost;
    std::ofstream mLog;
    std::vector<std::optional<int32_t>> mPreviousSettings;
    std::vector<Box> mBoxes;
    Step mStep = Step::Start;
    int mWaitedFrames = 0;
    int mShownFrames = 0;
    int mFreshFrames = 0;
    std::optional<FrameCapture::Frame> mFrame;
    int mFailures = 0;
};
