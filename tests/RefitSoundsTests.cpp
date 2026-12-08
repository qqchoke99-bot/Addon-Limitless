#include <doctest/doctest.h>
#include <map>
#include <memory>
#include "model/RefitSounds.h"
#include "pack/GunPackLoader.h"
#include "pack/GunPackParser.h"

using namespace tacz::model::refitsounds;
namespace pk = tacz::pack;
using tacz::model::refit::HitKind;

namespace {
class SoundPack final : public pk::PackSource {
public:
    std::string label = "sounds";
    std::map<std::string, std::string> files;
    SoundPack() { files["gunpack.meta.json"] = R"({"namespace":"demo","name":"Test","version":"1"})"; }
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> out;
        for (auto const& [path, text] : files) if (path.starts_with(prefix)) out.push_back(path);
        return out;
    }
    std::optional<std::string> read(std::string_view path) const override {
        auto it = files.find(std::string(path));
        return it == files.end() ? std::nullopt : std::optional(it->second);
    }
};

pk::AttachmentDisplay display(char const* json) { return pk::parseAttachmentDisplay(nlohmann::json::parse(json)); }

constexpr char Peq[] = R"({"sounds":{"install":"tacz:attachments/attachment_general_b","uninstall":"tacz:attachments/attachment_general_uninstall"}})";
}

TEST_CASE("Every Java refit Button clicks on press and a slider clicks on release") {
    for (auto widget : {Widget::Slot, Widget::Entry, Widget::Unload, Widget::PageUp, Widget::PageDown, Widget::Button}) {
        CHECK(playsClick(widget, Moment::Press));
        CHECK_FALSE(playsClick(widget, Moment::Release));
    }
    CHECK_FALSE(playsClick(Widget::Slider, Moment::Press));
    CHECK(playsClick(Widget::Slider, Moment::Release));
}

TEST_CASE("An inactive button does not click") {
    CHECK_FALSE(playsClick(Widget::Button, Moment::Press, false));
    CHECK(playsClick(Widget::Button, Moment::Press, true));
    CHECK(playsClick(Widget::Slider, Moment::Release, false)); // a slider has no inactive state in the refit screen
}

TEST_CASE("Hit kinds map to the widget that was pressed") {
    CHECK(widgetOf(HitKind::Slot, false) == Widget::Slot);
    CHECK(widgetOf(HitKind::Unload, false) == Widget::Unload);
    CHECK(widgetOf(HitKind::Entry, false) == Widget::Entry);
    CHECK(widgetOf(HitKind::PageUp, false) == Widget::PageUp);
    CHECK(widgetOf(HitKind::PageDown, false) == Widget::PageDown);
    CHECK_FALSE(widgetOf(HitKind::None, false));
    // a slot the gun does not allow is skipped by the hit test but is still a Java button
    CHECK(widgetOf(HitKind::None, true) == Widget::Slot);
}

TEST_CASE("Only a release over a slider clicks as a slider") {
    namespace mb = tacz::model::refitbuttons;
    CHECK(sliderReleaseClicks(mb::HitKind::Hue));
    CHECK(sliderReleaseClicks(mb::HitKind::Saturation));
    CHECK_FALSE(sliderReleaseClicks(mb::HitKind::Button));
    CHECK_FALSE(sliderReleaseClicks(mb::HitKind::None));
}

TEST_CASE("Uninstall plays only when the attachment can leave") {
    CHECK(uninstallPlays(true, true, false));
    CHECK(uninstallPlays(true, false, true));
    CHECK_FALSE(uninstallPlays(true, false, false));
    CHECK_FALSE(uninstallPlays(false, true, true));
}

TEST_CASE("Attachment display sounds are parsed and looked up by install and uninstall") {
    auto d = display(Peq);
    auto install = cue(&d, Refit::Install);
    REQUIRE(install);
    CHECK(install->sound.toString() == "tacz:attachments/attachment_general_b");
    CHECK_FALSE(install->data);
    auto uninstall = cue(&d, Refit::Uninstall);
    REQUIRE(uninstall);
    CHECK(uninstall->sound.toString() == "tacz:attachments/attachment_general_uninstall");
    auto plain = resolve(*install, 0.9f, 0.1f);
    CHECK(plain.volume == 1.f);
    CHECK(plain.pitch == 1.f);
}

TEST_CASE("A display without sounds or without the entry plays nothing") {
    CHECK_FALSE(cue(nullptr, Refit::Install));
    auto none = display(R"({"slot":"demo:a"})");
    CHECK(none.sounds.empty());
    CHECK_FALSE(cue(&none, Refit::Install));
    auto onlyInstall = display(R"({"sounds":{"install":"demo:a"}})");
    CHECK(cue(&onlyInstall, Refit::Install));
    CHECK_FALSE(cue(&onlyInstall, Refit::Uninstall));
    auto silenced = display(R"({"sounds":{"install":"","uninstall":null}})");
    CHECK_FALSE(cue(&silenced, Refit::Install));
    CHECK_FALSE(cue(&silenced, Refit::Uninstall));
}

TEST_CASE("The object syntax overrides volume and pitch and spreads them randomly") {
    auto d = display(R"({"sounds":{"install":{"id":"demo:a","volume":0.5,"pitch":2,"volume_random_range":0.25,"pitch_random_range":1},
        "uninstall":{"id":"demo:b","volume":3}}})");
    auto install = cue(&d, Refit::Install);
    REQUIRE(install);
    REQUIRE(install->data);
    auto low = resolve(*install, 0.f, 0.f), mid = resolve(*install, 0.5f, 0.5f), high = resolve(*install, 1.f, 1.f);
    CHECK(low.volume == doctest::Approx(0.25f));
    CHECK(mid.volume == doctest::Approx(0.5f));
    CHECK(high.volume == doctest::Approx(0.75f));
    CHECK(low.pitch == doctest::Approx(1.f));
    CHECK(mid.pitch == doctest::Approx(2.f));
    CHECK(high.pitch == doctest::Approx(3.f));
    auto uninstall = cue(&d, Refit::Uninstall);
    REQUIRE(uninstall);
    CHECK(resolve(*uninstall, 0.9f, 0.9f).volume == doctest::Approx(3.f));
    CHECK(resolve(*uninstall, 0.9f, 0.9f).pitch == doctest::Approx(1.f)); // not set: Java's fallback of 1
}

TEST_CASE("Invalid attachment sound entries fail the display like gun displays do") {
    CHECK_THROWS(display(R"({"sounds":{"install":{"volume":1}}})"));
    CHECK_THROWS(display(R"({"sounds":{"install":{"id":"demo:a","volume":-1}}})"));
    CHECK_THROWS(display(R"({"sounds":{"install":{"id":"demo:a","pitch":0}}})"));
    CHECK_THROWS(display(R"({"sounds":{"install":7}})"));
    CHECK_THROWS(display(R"({"sounds":[]})"));
}

TEST_CASE("The registry reports attachment sounds that no pack provides") {
    auto pack = std::make_unique<SoundPack>();
    auto& files = pack->files;
    files["data/demo/index/attachments/peq.json"] = R"({"name":"n","data":"demo:peq","display":"demo:peq","type":"laser"})";
    files["data/demo/data/attachments/peq.json"] = "{}";
    files["assets/demo/display/attachments/peq.json"] =
        R"({"sounds":{"install":"demo:attachments/present","uninstall":"demo:attachments/absent"}})";
    files["assets/demo/tacz_sounds/attachments/present.ogg"] = "ogg";
    std::vector<std::unique_ptr<pk::PackSource>> sources;
    sources.push_back(std::move(pack));
    pk::GunPackRegistry packs;
    std::vector<std::string> logs;
    packs.load(std::move(sources), [&](auto const& s) { logs.push_back(s); }, [](auto const&) {});
    auto id = pk::ResourceId{"demo", "peq"};
    REQUIRE(packs.attachment(id));
    REQUIRE(packs.attachmentAssetIssues().size() == 1);
    auto const& issues = packs.attachmentAssetIssues().at(id);
    REQUIRE(issues.size() == 1);
    CHECK(issues[0].find("demo:attachments/absent") != std::string::npos);
    CHECK(issues[0].find("assets/demo/tacz_sounds/attachments/absent.ogg") != std::string::npos);
    bool logged = false;
    for (auto const& line : logs) logged = logged || line.find("[attachment-assets] demo:peq") != std::string::npos;
    CHECK(logged);
    packs.clear();
    CHECK(packs.attachmentAssetIssues().empty());
}
