// The editor without a window. Every page is drawn by the portable renderer (the one Windows and
// Linux use), then knobs, pictures, menus, wheels and typed values are worked as the mouse and
// keyboard would, and the engine's settings are checked.

#include "../src/gui/PhsEditor.hpp"
#include "../src/gui/PhsHelp.hpp"
#include "../src/gui/PhsSoftwareCanvas.hpp"
#include <chrono>
#include <cstdio>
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
            const bool stage = i == kParamModelType || i == kParamResonator || i == kParamPickupType || i == kParamAmpType;
            if (!stage && *helpFor(i) == 0) { help = false; std::printf("    no help: %s\n", kParamMetadata[i].name); }
        }
        check(help, "Every control has a help text");
        // Controls lie inside the window and do not cover each other
        bool apart = true;
        for (int p = 0; p < Editor::kNumPages; ++p) {
            page(p);
            std::vector<Rect> all;
            for (const auto& k : p == 0 ? editor->knobs_ : editor->modKnobs_) all.push_back(k.rect.inset(1.0f, 1.0f));
            if (p != 0) {
                for (const auto& s : editor->modSteppers_) all.push_back(s.rect);
                for (const auto& s : editor->modSliders_) all.push_back(s.rect);
            }
            for (const auto& t : p == 0 ? editor->panelToggles_ : editor->toggles_) all.push_back(t.rect);
            for (size_t i = 0; i < all.size(); ++i) {
                if (all[i].x < 16.0f || all[i].maxX() > kEditorWidth - 16.0f || all[i].y < 130.0f || all[i].maxY() > 636.0f) { apart = false; std::printf("    page %d: a control leaves the page\n", p); }
                for (size_t j = 0; j < i; ++j) if (Editor::overlaps(all[i], all[j])) { apart = false; std::printf("    page %d: controls %zu and %zu overlap at %.0f,%.0f\n", p, j, i, all[i].x, all[i].y); }
            }
        }
        check(apart, "Controls stay on their page and off each other");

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

int main() { return std::make_unique<phs::gui::EditorTest>()->run(); }
