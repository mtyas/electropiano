// The editor without a window. Every page is drawn by the portable renderer (the one Windows and
// Linux use), then knobs, pictures, menus, wheels and typed values are worked as the mouse and
// keyboard would, and the engine's settings are checked.

#include "../src/gui/PhsEditor.hpp"
#include "../src/gui/PhsHelp.hpp"
#include "../src/gui/PhsSoftwareCanvas.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <thread>

namespace phs::gui {

struct EditorTest {
    std::unique_ptr<PhsSynthEngine> engine = std::make_unique<PhsSynthEngine>();
    std::unique_ptr<Editor> editor;
    SoftwareCanvas canvas;
    int failures = 0;
    double clock = 10.0;

    void check(bool ok, const char* what) {
        std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
        failures += ok ? 0 : 1;
    }
    float at(uint32_t id) const { return engine->getParamNormalized(id); }
    void draw() { editor->draw(canvas); }
    void block() { float l[256], r[256]; engine->processBlock(l, r, 256); }
    void page(int p) { editor->page_ = p; editor->forceRedraw_ = true; draw(); }
    void press(float x, float y) { clock += 1.0; editor->mouseDown(x, y, false, clock); }
    void click(float x, float y) { press(x, y); editor->mouseUp(x, y); draw(); }
    void drag(float x0, float y0, float x1, float y1) {
        press(x0, y0);
        for (int i = 1; i <= 8; ++i) { editor->mouseDrag(x0 + (x1 - x0) * i / 8.0f, y0 + (y1 - y0) * i / 8.0f); draw(); }
        editor->mouseUp(x1, y1);
        draw();
    }
    void type(const char* text) { for (; *text; ++text) editor->keyChar(static_cast<uint32_t>(*text)); }
    const Editor::Pad* pad(uint32_t id) const {
        for (const auto& p : editor->pads_) if (p.idX == id || p.idY == id) return &p;
        return nullptr;
    }
    bool dragPad(uint32_t id, float dx, float dy) {
        const auto* p = pad(id);
        if (!p) return false;
        const float before = at(id), x = std::clamp(p->hx, p->hit.x + 1.0f, p->hit.maxX() - 1.0f), y = std::clamp(p->hy, p->hit.y + 1.0f, p->hit.maxY() - 1.0f);
        drag(x, y, x + dx, y + dy);
        return std::fabs(at(id) - before) > 0.02f;
    }

    const Rect& tile(InstrumentKind k) const { return editor->instrumentTiles_[k]; }
    void choose(InstrumentKind k) { click(tile(k).midX(), tile(k).midY()); }
    bool shows(uint32_t id) const {
        for (const auto& k : editor->knobs_) if (k.paramId == id) return true;
        for (const auto& c : editor->choices_) if (c.param == id) return true;
        return false;
    }
    void pick(uint32_t id, int option) {
        for (const auto& c : editor->choices_) {
            if (c.param != id) continue;
            const float w = c.rect.w / static_cast<float>(c.labels.size());
            const float x = c.rect.x + w * (static_cast<float>(option) + 0.5f), y = c.rect.midY();
            click(x, y);
            return;
        }
        check(false, "A choice is missing");
    }

    void instruments() {
        std::printf("Instruments\n");
        page(Editor::kPageSound);
        editor->setParam(kParamHammerHardness, 0.61f);
        bool all = true;
        for (int i = kNumKinds - 1; i >= 0; --i) {
            choose(static_cast<InstrumentKind>(i));
            float v[kNumParams];
            for (uint32_t p = 0; p < kNumParams; ++p) v[p] = at(p);
            all = all && editor->instrument() == i && instrumentKind(v) == i;
        }
        check(all, "Each of the six opens with one click");
        check(std::fabs(at(kParamHammerHardness) - 0.61f) < 1e-5f, "and leaves the knobs alone");
        choose(kKindRhodes);
        check(shows(kParamStrikePosition) && shows(kParamEra) && !shows(kParamMute) && !shows(kParamClavTone) && !shows(kParamResonator), "A Rhodes shows a Rhodes's controls");
        choose(kKindClavinet);
        check(shows(kParamClavTone) && shows(kParamClavPickups) && shows(kParamMute) && !shows(kParamPickupDistance) && !shows(kParamEra), "A Clavinet its rockers and pickups");
        pick(kParamClavTone, 3);
        pick(kParamClavPickups, 1);
        check(stepIndex(at(kParamClavTone), 4) == 3 && stepIndex(at(kParamClavPickups), 3) == 1, "which switch");
        engine->undo();
        engine->undo();
        engine->undo();
        draw();
        check(editor->instrument() == kKindRhodes && shows(kParamEra), "One undo goes back to the instrument before");
        choose(kKindGrand);
        bool idle = true;
        for (const auto& k : editor->knobs_) if (editor->knobInactive(k.paramId, editor->stages())) idle = false;
        choose(kKindPianet);
        for (const auto& k : editor->knobs_) if (editor->knobInactive(k.paramId, editor->stages())) idle = false;
        check(idle, "No knob of the grand or the Pianet is without effect");
        choose(kKindHybrid);
        pick(kParamPickupType, 0);
        pick(kParamModelType, 0);
        check(editor->instrument() == kKindHybrid && shows(kParamResonator), "A hybrid stays open while its parts change");
        pick(kParamAmpType, 0);
        choose(kKindRhodes);
        check(editor->instrument() == kKindRhodes, "until another instrument is chosen");
        Rect dyno{};
        for (const auto& t : editor->panelToggles_) if (t.paramId == kParamModelType) dyno = t.rect;
        click(dyno.midX(), dyno.midY());
        check(stepIndex(at(kParamModelType), 3) == 1 && editor->instrument() == kKindRhodes, "The Dyno switch");
        click(dyno.midX(), dyno.midY());
        check(stepIndex(at(kParamModelType), 3) == 0, "and off");
        for (const auto& p : editor->panels_) if (p.page == Editor::kPageSpace) { click(p.title.midX(), p.title.midY()); break; }
        check(editor->page_ == Editor::kPageSpace, "A panel's title opens its page");
        page(Editor::kPageSound);
        editor->setParam(kParamHammerHardness, 0.31f);
        const auto start = std::chrono::steady_clock::now();
        draw();
        std::printf("    the whole window with a new note picture: %.1f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }

    void row(int k) {
        const Rect l = editor->presetListRect();
        click(l.x + 90.0f, l.maxY() - 4.0f - 24.0f * (static_cast<float>(k) + 0.5f));
    }
    void group(int g) { click(editor->groupRects_[g].midX(), editor->groupRects_[g].midY()); }

    void browser() {
        std::printf("Presets\n");
        auto& manager = engine->getPresetManager();
        click(editor->presetBox_.midX(), editor->presetBox_.midY());
        check(editor->browserOpen_, "A click on the name opens the browser");
        size_t sum = 0;
        for (int g = Editor::kGroupKinds; g < Editor::kNumGroups; ++g) { sum += editor->presetsIn(g).size(); if (editor->presetsIn(g).size() < 5) sum += 1000; }
        check(sum == manager.getPresets().size(), "Every preset is under one instrument, at least five under each");
        group(Editor::kGroupKinds + kKindClavinet);
        row(1);
        const auto clavs = editor->presetsIn(Editor::kGroupKinds + kKindClavinet);
        check(editor->browserOpen_ && engine->getCurrentPreset() == clavs[1] && editor->instrument() == kKindClavinet, "A click loads and stays open");
        editor->keyAction(Key::Down);
        check(engine->getCurrentPreset() == clavs[2], "Arrow down loads the next");
        editor->keyAction(Key::Up);
        editor->keyAction(Key::Up);
        editor->keyAction(Key::Up);
        check(engine->getCurrentPreset() == clavs.back(), "Arrow up goes round");
        const Rect l = editor->presetListRect();
        click(l.x + 14.0f, l.maxY() - 16.0f);
        check(manager.getPreset(clavs[0])->isFavorite && editor->presetsIn(Editor::kGroupFavourites).size() == 1, "The star makes a favourite");
        bool inside = true;
        for (int i = 0; i < 20; ++i) { click(editor->browserRandom_.midX(), editor->browserRandom_.midY()); inside = inside && editor->instrument() == kKindClavinet; }
        check(inside, "Random stays in the group");
        editor->keyAction(Key::Enter);
        draw();
        check(!editor->browserOpen_, "Return closes");
        for (int i = 0; i < 9; ++i) click(editor->presetNext_.midX(), editor->presetNext_.midY());
        check(editor->instrument() == kKindClavinet, "The arrows of the window stay in the group too");
        const auto recent = manager.getRecent();
        check(!recent.empty() && recent[0] == engine->getCurrentPreset(), "Last used begins with the one loaded last");

        // Save, replace, rename, delete
        click(editor->saveBtn_.midX(), editor->saveBtn_.midY());
        const auto name = [&](const char* text) { while (!editor->saveName_.empty()) editor->keyAction(Key::Backspace); type(text); draw(); };
        name("Clavinet D6 Funk");
        editor->keyAction(Key::Enter);
        check(editor->saveOpen_, "A factory preset's name is refused");
        name("Zz test one");
        editor->keyAction(Key::Enter);
        draw();
        const int one = manager.indexOf("Zz test one");
        check(!editor->saveOpen_ && one >= 0 && engine->getCurrentPreset() == one, "A preset is saved and is the one loaded");
        editor->setParam(kParamMute, 0.77f);
        click(editor->saveBtn_.midX(), editor->saveBtn_.midY());
        check(manager.wouldReplace(editor->saveName_) == one, "Saving again offers to replace it");
        editor->keyAction(Key::Enter);
        check(manager.indexOf("Zz test one") == one && std::fabs(manager.getPreset(one)->values[kParamMute] - 0.77f) < 1e-3f, "and does");
        manager.setFavorite(one, true);
        click(editor->presetBox_.midX(), editor->presetBox_.midY());
        group(Editor::kGroupOwn);
        click(editor->browserRename_.midX(), editor->browserRename_.midY());
        name("Aa test two");
        editor->keyAction(Key::Enter);
        draw();
        const int two = manager.indexOf("Aa test two");
        check(two >= 0 && manager.indexOf("Zz test one") < 0 && manager.getPreset(two)->isFavorite && engine->getCurrentPreset() == two, "Renaming keeps the star and the preset loaded");
        // A project knows its preset by name when the list has changed around it
        const auto state = engine->saveState();
        engine->loadPreset(0, false);
        const float defaults[kNumParams] = {};
        manager.saveUserPreset("Aa test before it", PresetCategory::User, "", "", defaults);
        engine->setState(state.data(), state.size());
        check(manager.getPreset(engine->getCurrentPreset()) && manager.getPreset(engine->getCurrentPreset())->name == "Aa test two", "A project finds its preset again by name");
        const auto deleteNamed = [&](const char* n) {
            editor->selectedPreset_ = manager.indexOf(n);
            draw();
            click(editor->browserDelete_.midX(), editor->browserDelete_.midY());
            return manager.indexOf(n) < 0;
        };
        const auto kept = std::filesystem::path(PhsPresetManager::deletedDirectory()) / "Aa test two.phspreset";
        check(deleteNamed("Aa test two") && deleteNamed("Aa test before it") && std::filesystem::exists(kept), "A deleted preset can be found in its folder");
        check(engine->getCurrentPreset() < 0 && editor->browserOpen_, "and is not named any more");
        type("rhodes mk v");
        draw();
        bool found = !editor->visiblePresets().empty();
        editor->group_ = Editor::kGroupAll;
        found = !editor->visiblePresets().empty();
        for (int i : editor->visiblePresets()) found = found && instrumentName(manager.getPreset(i)->values.data()).find("Mk V") != std::string::npos;
        check(found, "The search finds instruments");
        editor->keyAction(Key::Escape);
        editor->keyAction(Key::Escape);
        check(!editor->browserOpen_, "Escape closes");
        manager.setFavorite(manager.indexOf("Clavinet D6 Funk"), false);
        engine->loadPreset(0, false);
        draw();
    }

    int run() {
        engine->prepare(48000.0f);
        editor = std::make_unique<Editor>(engine.get(), EditorHost{});
        canvas.resize(kEditorWidth, kEditorHeight);

        std::printf("Pages\n");
        for (int p = 0; p < Editor::kNumPages; ++p) page(p);
        page(Editor::kPageSound);
        check(!editor->wantsRedraw(), "Nothing is drawn again while nothing changes");
        bool help = true;
        for (uint32_t i = 0; i < kNumParams; ++i) {
            if (*helpFor(i) == 0) { help = false; std::printf("    no help: %s\n", kParamMetadata[i].name); }
        }
        check(help, "Every control has a help text");
        // Controls lie inside the window and do not cover each other, whatever the instrument
        bool apart = true;
        for (int at = 0; at < Editor::kNumPages + kNumKinds; ++at) {
            const int p = at < Editor::kNumPages ? at : 0;
            if (at >= Editor::kNumPages) editor->chooseInstrument(static_cast<InstrumentKind>(at - Editor::kNumPages));
            page(p);
            std::vector<Rect> all;
            for (const auto& k : p == 0 ? editor->knobs_ : editor->modKnobs_) all.push_back(k.rect.inset(1.0f, 1.0f));
            if (p != 0) {
                for (const auto& s : editor->modSteppers_) all.push_back(s.rect);
                for (const auto& s : editor->modSliders_) all.push_back(s.rect);
            }
            for (const auto& t : p == 0 ? editor->panelToggles_ : editor->toggles_) all.push_back(t.rect);
            if (p == 0) {
                for (const auto& ch : editor->choices_) all.push_back(ch.rect);
                for (const auto& m : editor->panels_) if (m.page != 0) all.push_back(m.title);
                all.push_back(editor->noteView_);
            }
            for (size_t i = 0; i < all.size(); ++i) {
                if (all[i].x < 16.0f || all[i].maxX() > kEditorWidth - 16.0f || all[i].y < 130.0f || all[i].maxY() > 636.0f) { apart = false; std::printf("    page %d: a control leaves the page\n", p); }
                for (size_t j = 0; j < i; ++j) if (Editor::overlaps(all[i], all[j])) { apart = false; std::printf("    page %d: controls %zu and %zu overlap at %.0f,%.0f\n", p, j, i, all[i].x, all[i].y); }
            }
        }
        check(apart, "Controls stay on their page and off each other");
        editor->chooseInstrument(kKindRhodes);
        instruments();
        browser();

        std::printf("Typing\n");
        page(Editor::kPageSound);
        const auto typeInto = [&](uint32_t id, const char* text) {
            const Rect r = editor->valueRect(id);
            click(r.midX(), r.midY() + 2.0f);
            type(text);
            editor->keyAction(Key::Enter);
            draw();
        };
        typeInto(kParamBassBoost, "6");
        check(std::fabs(eqDb(at(kParamBassBoost)) - 6.0f) < 0.1f, "6 typed into Bass gives +6 dB");
        typeInto(kParamDelayTime, "0.4 s");
        check(std::fabs(delayTimeSec(at(kParamDelayTime)) - 0.4f) < 0.003f, "0.4 s typed into the echo time");
        editor->setParam(kParamPickupType, 1.0f);
        draw();
        typeInto(kParamPickupResonance, "300");
        check(editor->valueText(kParamPickupResonance, at(kParamPickupResonance), editor->stages()).compare(0, 2, "30") == 0
              || editor->valueText(kParamPickupResonance, at(kParamPickupResonance), editor->stages()).compare(0, 2, "29") == 0, "300 typed into a knob that shows picofarads");
        editor->setParam(kParamPickupType, 0.0f);
        draw();
        const float before = at(kParamTrebleBoost);
        {
            const Rect r = editor->valueRect(kParamTrebleBoost);
            click(r.midX(), r.midY() + 2.0f);
            type("9");
            editor->keyAction(Key::Escape);
            check(at(kParamTrebleBoost) == before && editor->typingParam_ == kNumParams, "Escape leaves the value alone");
        }
        page(Editor::kPageMod);
        editor->setParam(kParamPressureAmt, 0.5f);
        draw();
        {
            const Rect r = editor->valueRect(kParamPressureAmt);
            click(r.midX(), r.midY());
            check(at(kParamPressureAmt) == 0.5f, "Clicking a slider's number does not move the slider");
            type("-20%");
            editor->keyAction(Key::Enter);
            check(std::fabs(modAmount(at(kParamPressureAmt)) + 0.2f) < 0.005f, "-20% typed into a slider");
        }

        std::printf("Pictures\n");
        editor->setParam(kParamPedalType, 1.0f / 3.0f);
        page(Editor::kPageFx);
        const struct { int page; uint32_t id; float dx, dy; const char* what; } moves[] = {
            {Editor::kPageFx, kParamPedalAmount, 0, 15, "The pedal's drive"}, {Editor::kPageFx, kParamPedalTone, 30, 0, "The pedal's tone"},
            {Editor::kPageFx, kParamWahFreq, 20, 0, "The filter's frequency"}, {Editor::kPageFx, kParamWahReso, 0, 10, "The filter's resonance"},
            {Editor::kPageFx, kParamPhaserCenter, -15, 0, "The phaser's centre"}, {Editor::kPageFx, kParamPhaserDepth, 0, 12, "The phaser's depth"},
            {Editor::kPageFx, kParamChorusRate, 20, 0, "The chorus's rate"}, {Editor::kPageFx, kParamChorusDelay, 0, 12, "The chorus's delay"},
            {Editor::kPageSpace, kParamReverbPreDelay, 14, 0, "The reverb's pre-delay"}, {Editor::kPageSpace, kParamReverbMix, 0, 12, "The reverb's mix"},
            {Editor::kPageSpace, kParamDelayTime, -20, 0, "The echo's time"}, {Editor::kPageSpace, kParamDelayMix, 0, 30, "The echo's mix"},
            {Editor::kPageSpace, kParamDelayFeedback, 0, 14, "The echo's repeats"}, {Editor::kPageSpace, kParamReverbDecay, 25, 0, "The reverb's decay"},
            {Editor::kPageDynamics, kParamCompThresh, -30, 0, "The threshold"}, {Editor::kPageDynamics, kParamCompRatio, 0, 20, "The ratio"},
            {Editor::kPageMod, kParamLfo1Rate, 40, 0, "The LFO's rate"}};
        for (const auto& m : moves) {
            if (editor->page_ != m.page) page(m.page);
            check(dragPad(m.id, m.dx, m.dy), m.what);
        }
        editor->setParam(kParamCabType, 1.0f / 9.0f);
        page(Editor::kPageSpace);
        check(dragPad(kParamCabMic, 0, 25) && dragPad(kParamCabDistance, 25, 0), "The microphone");
        editor->setParam(kParamPedalType, 1.0f);
        page(Editor::kPageFx);
        check(dragPad(kParamPedalAmount, 20, 0), "The wah pedal");
        {
            const float ratio = at(kParamCompRatio);
            page(Editor::kPageDynamics);
            const auto* p = pad(kParamCompRatio);
            const float want = p->normY(p->hy);
            check(std::fabs(want - ratio) < 0.03f, "A point stands where its setting is");
        }

        std::printf("Modulation\n");
        page(Editor::kPageSound);
        Rect hardness{};
        for (const auto& k : editor->knobs_) if (k.paramId == kParamHammerHardness) hardness = k.rect;
        editor->rightMouseDown(hardness.midX(), hardness.midY());
        draw();
        int line = -1;
        for (size_t i = 0; i < editor->menuItems_.size(); ++i) if (editor->menuItems_[i].label == "Move with LFO 1") line = static_cast<int>(i);
        check(line >= 0, "The menu offers modulation");
        press(editor->menuRect_.midX(), editor->menuRect_.maxY() - 6.0f - 24.0f * (static_cast<float>(line) + 0.5f));
        editor->mouseUp(0, 0);
        engine->noteOn(60, 0.8f);
        editor->setParam(kParamLfo1Rate, 0.6f);
        for (int i = 0; i < 40; ++i) block();
        draw();
        int moved = 0;
        for (int i = 0; i < 60; ++i) {
            block();
            for (const Rect& r : editor->dirtyRects()) if (r.w < 200.0f && r.contains(hardness.midX(), hardness.midY())) { ++moved; draw(); break; }
        }
        check(editor->modOn_[kParamHammerHardness] && moved > 10, "The knob shows its modulation moving, and only it is drawn again");
        editor->removeModulation(kParamHammerHardness);
        draw();
        check(!editor->modOn_[kParamHammerHardness], "Modulation can be removed");

        std::printf("Wheels, help and undo\n");
        press(editor->modWheel_.midX(), editor->modWheel_.y + 30.0f);
        editor->mouseDrag(editor->modWheel_.midX(), editor->modWheel_.maxY() - 4.0f);
        editor->mouseUp(0, 0);
        press(editor->pitchWheel_.midX(), editor->pitchWheel_.maxY() - 6.0f);
        block();
        check(engine->getScopeSnapshot().modWheel > 0.95f, "The modulation wheel can be dragged");
        check(engine->getScopeSnapshot().pitchBend > 0.9f, "The pitch wheel bends");
        editor->mouseUp(0, 0);
        block();
        check(std::fabs(engine->getScopeSnapshot().pitchBend) < 0.001f, "and springs back");
        draw();
        editor->mouseMove(hardness.midX(), hardness.midY());
        draw();
        std::this_thread::sleep_for(std::chrono::milliseconds(620));
        editor->dirtyRects();
        check(editor->tipShown_, "Help appears once the mouse rests");
        draw();
        editor->mouseLeave();
        check(!editor->tipShown_, "and goes when it leaves");
        const float volume = at(kParamMasterVolume);
        for (const auto& k : editor->knobs_) if (k.paramId == kParamMasterVolume)
            for (int i = 0; i < 5; ++i) editor->scroll(k.rect.midX(), k.rect.midY(), -1.0f);
        check(at(kParamMasterVolume) < volume - 0.03f, "The mouse wheel turns a knob");
        engine->undo();
        check(std::fabs(at(kParamMasterVolume) - volume) < 0.001f, "One undo takes the whole turn back");

        std::printf("Values\n");
        bool zero = true;
        for (uint32_t id = 0; id < kNumParams; ++id)
            for (int i = 0; i <= 4000; ++i) {
                char b[64];
                formatParamDisplay(id, static_cast<float>(i) / 4000.0f, b, sizeof(b));
                if (std::strncmp(b, "-0 ", 3) == 0 || std::strncmp(b, "-0%", 3) == 0 || std::strncmp(b, "-0.0 ", 5) == 0 || std::strncmp(b, "-0.00", 5) == 0) zero = false;
            }
        check(zero, "No value reads minus zero");
        std::printf(failures == 0 ? "ALL EDITOR CHECKS PASSED\n" : "%d EDITOR CHECKS FAILED\n", failures);
        return failures == 0 ? 0 : 1;
    }
};

} // namespace phs::gui

int main() {
    // The user's own presets are left out of this: the test has a folder of its own
    const auto folder = std::filesystem::temp_directory_path() / ("electropiano-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(folder);
#if defined(_WIN32)
    _putenv_s("APPDATA", folder.string().c_str());
#else
    setenv("HOME", folder.c_str(), 1);
    unsetenv("XDG_DATA_HOME");
#endif
    const int result = std::make_unique<phs::gui::EditorTest>()->run();
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    return result;
}
