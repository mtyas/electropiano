#pragma once

// The electropiano editor: layout, drawing and interaction, shared by every platform.
// It draws through phs::gui::Canvas and receives input in logical coordinates with the
// origin at the bottom-left (y up). Platform hosts (Cocoa, Win32, X11) only forward
// events, provide a Canvas and repaint when wantsRedraw() says so.

#include "../dsp/PhsSynthEngine.hpp"
#include "../dsp/PhsTuningLibrary.hpp"
#include "PhsCanvas.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace phs {

// Callback invoked when the user changes a parameter in the editor, so the plugin wrapper
// (VST3 / CLAP / AU) can notify the host for automation.
using ParamChangeCallback = std::function<void(uint32_t paramId, float normalizedValue)>;

static constexpr int kEditorWidth = 900;
static constexpr int kEditorHeight = 776;

// Editor zoom (1 = 900 x 776), remembered between sessions in the user data folder
float loadEditorZoom();
void saveEditorZoom(float zoom);
inline int scaledEditorWidth(float zoom) { return static_cast<int>(kEditorWidth * zoom + 0.5f); }
inline int scaledEditorHeight(float zoom) { return static_cast<int>(kEditorHeight * zoom + 0.5f); }

namespace gui {

struct EditorHost {
    ParamChangeCallback paramChanged;
    std::function<void(const std::string& url)> openUrl;
    // Asks the platform view to change the editor's zoom (it resizes itself and tells the host)
    std::function<void(float zoom)> requestZoom;
    // Shows a file chooser for a Scala file; returns the path, or "" (absent where unsupported)
    std::function<std::string()> chooseTuningFile;
    // The same for an impulse response (.wav)
    std::function<std::string()> chooseImpulseFile;
};

enum class Key { Escape, Enter, Backspace, Up, Down };

class Editor {
public:
    Editor(PhsSynthEngine* engine, EditorHost host);

    void draw(Canvas& c);
    // Draws only what `area` (logical coordinates) needs; the canvas is already clipped to it
    void draw(Canvas& c, const Rect& area);

    // Input in logical coordinates (origin bottom-left, y up). timeSec is any monotonic clock.
    void mouseDown(float x, float y, bool fine, double timeSec);
    void mouseDrag(float x, float y);
    void mouseUp(float x, float y);
    // The mouse moving with no button down, and leaving the editor: help and highlights
    void mouseMove(float x, float y);
    void mouseLeave();
    void rightMouseDown(float x, float y);
    void scroll(float x, float y, float deltaLines);
    bool keyChar(uint32_t codepoint);
    bool keyAction(Key k);

    // True when anything visible has changed since the last draw()
    bool wantsRedraw();
    // What to repaint: nothing, the parts that animate on their own (meters, keys, analysers),
    // or the whole editor (one rect covering it) when anything else changed
    std::vector<Rect> dirtyRects();
    void detachEngine() { engine_ = nullptr; }
    // The zoom the platform view is drawing at (shown on the Play page)
    void setZoom(float zoom) { zoom_ = zoom; forceRedraw_ = true; }
    float zoom() const { return zoom_; }

private:
    friend struct EditorTest;
    enum class PanelKind { Resonator, Pickup, Amp, EnvFilter, Phaser, Chorus, Echo, Reverb, Output };
    struct Knob { uint32_t paramId; Rect rect; float radius; bool bipolar; };
    // page: where this module is shown in full (0: nowhere else)
    struct Panel { Rect rect; PanelKind kind; int page = 0; Rect title{}; };
    // A row of choices for one stepped parameter, all of them in sight
    struct Choice { uint32_t param; Rect rect; std::vector<const char*> labels; const char* caption; Rect captionRect; };
    struct Stages { bool reed = false, electrostatic = false, amp200A = false; int keyboard = 0; };
    // The instrument shown: a mix that happens to be a Rhodes or a Wurlitzer stays under Hybrid while it is being put together
    InstrumentKind instrument() const;
    void chooseInstrument(InstrumentKind kind);
    void syncLayout();
    struct MenuItem { std::string label; int action; };
    // A point on a picture that sets one or two parameters when it is dragged. norm turns a
    // position on the picture into a parameter's 0..1
    using ToNorm = std::function<float(float)>;
    struct Pad { Rect hit; float hx, hy; uint32_t idX, idY; ToNorm normX, normY; const char* help; };
    struct Tip { Rect anchor{}; std::string title, text; uint32_t param = kNumParams; };

    void layout();
    Stages stages() const;
    void setParam(uint32_t id, float v);
    std::string valueText(uint32_t id, float norm, const Stages& s) const;
    const char* knobLabel(uint32_t id, const Stages& s) const;
    const char* panelTitle(PanelKind k, const Stages& s) const;
    bool knobInactive(uint32_t id, const Stages& s) const;

    void drawHeader(Canvas& c);
    void drawInstruments(Canvas& c);
    void drawInstrumentIcon(Canvas& c, InstrumentKind kind, const Rect& r, Color col) const;
    void drawChoice(Canvas& c, const Choice& ch);
    bool mouseDownChoice(float x, float y);
    void drawNote(Canvas& c);
    void drawPanels(Canvas& c);
    void drawKnob(Canvas& c, const Knob& k, bool dragged);
    void drawModPanel(Canvas& c);
    void drawPageBar(Canvas& c);
    void drawPage(Canvas& c);
    void drawLabMod(Canvas& c, const Rect& area);
    void drawLabMaterials(Canvas& c, const Rect& area);
    void drawLabFx(Canvas& c, const Rect& area);
    void drawLfoView(Canvas& c, const Rect& r, int lfo);
    // Pictures (PhsEditorViews.cpp)
    float norm(uint32_t id) const { return engine_ ? engine_->getParamNormalized(id) : kParamMetadata[id].defaultValue; }
    void drawPlot(Canvas& c, const Rect& r) const;
    void addPad(Canvas& c, const Rect& hit, float hx, float hy, uint32_t idX, ToNorm normX, uint32_t idY, ToNorm normY, const char* help);
    int padAt(float x, float y) const;
    bool mouseDownPads(float x, float y, bool fine, double timeSec);
    void dragPad(float x, float y);
    void drawPedalView(Canvas& c, const Rect& r);
    void drawFilterView(Canvas& c, const Rect& r);
    void drawPhaserView(Canvas& c, const Rect& r);
    void drawChorusView(Canvas& c, const Rect& r);
    void drawMicView(Canvas& c, const Rect& r, bool enabled);
    void drawReverbView(Canvas& c, const Rect& r);
    void drawEchoView(Canvas& c, const Rect& r);
    // Modulation: what every parameter is being moved by right now, and by how much at most
    void readModulation();
    int knobLook(uint32_t id) const;
    std::string modulationText(uint32_t id) const;
    void assignModulation(uint32_t id, int source);
    void removeModulation(uint32_t id);
    // Help for whatever is under the mouse
    bool tipAt(float x, float y, Tip& out) const;
    void hideTip();
    void drawTip(Canvas& c);
    // Typing a value
    bool parseValue(uint32_t id, const std::string& text, float& out) const;
    void startTyping(uint32_t id, const Rect& where);
    void finishTyping(bool keep);
    void drawTyping(Canvas& c);
    Rect valueRect(uint32_t id) const;
    void setWheel(int wheel, float y);
    void noteScroll(uint32_t id);
    void drawLabSpace(Canvas& c, const Rect& area);
    void drawLabEq(Canvas& c, const Rect& area);
    void drawLabDynamics(Canvas& c, const Rect& area);
    void drawPartialMap(Canvas& c, const Rect& card);
    void drawCurveGrid(Canvas& c, const Rect& plot, float dbLo, float dbHi, float dbStep);
    void openList(uint32_t id, const Rect& anchor);
    void drawList(Canvas& c);
    bool mouseDownList(float x, float y);
    void setEqNode(int band, float x, float y);
    void drawLabPlay(Canvas& c, const Rect& area);
    bool mouseDownPlay(float x, float y);
    void drawLabKeys(Canvas& c, const Rect& area);
    bool mouseDownKeys(float x, float y, bool toZero);
    bool mouseDownSpace(float x, float y);
    void paintKeys(float x, float y);
    void refreshTunings();
    void selectTuning(int index);
    void drawMeter(Canvas& c, const Rect& r, float level01, bool reverse = false);
    void drawCard(Canvas& c, const Rect& r, const char* title);
    void drawStepper(Canvas& c, const Rect& r, uint32_t id, bool enabled = true);
    void drawSlider(Canvas& c, const Rect& r, uint32_t id, bool enabled = true);
    void drawScope(Canvas& c, const Rect& r);
    void addStepper(Canvas& c, const Rect& r, uint32_t id, bool enabled = true);
    // Effect on/off switches: a small lit pill, clicked to toggle
    void drawToggle(Canvas& c, const Rect& r, uint32_t id, const char* label = nullptr);
    void addToggle(Canvas& c, const Rect& r, uint32_t id, const char* label = nullptr);
    bool mouseDownToggle(float x, float y);
    // The switch that turns off the effect a knob belongs to (kNumParams for none)
    static uint32_t effectSwitchFor(uint32_t paramId);
    bool effectOff(uint32_t paramId) const;
    void setCustomTuningFromY(int pitchClass, float y);
    void addSlider(Canvas& c, const Rect& r, uint32_t id, bool enabled = true);
    void stepParam(uint32_t id, int dir);
    bool mouseDownModPanel(float x, float y, bool fine, double timeSec);
    void beginKnobDrag(uint32_t id, float y, bool fine);
    void setSliderFromX(int index, float x);
    void drawPerformance(Canvas& c);
    void drawPresetBrowser(Canvas& c);
    void drawSaveDialog(Canvas& c);
    void drawAbout(Canvas& c);
    void drawMenu(Canvas& c);
    Rect modalFrame(Canvas& c, float w, float h, const char* title, Rect& closeRect);
    void modalButton(Canvas& c, const Rect& r, const char* label, bool primary, bool enabled = true);
    void headerButton(Canvas& c, const Rect& r, int icon, const char* label, bool enabled, bool active);
    void drawCentered(Canvas& c, const std::string& s, const Rect& r, const TextStyle& st, Color col);
    std::vector<std::string> wrap(Canvas& c, const std::string& text, float width, const TextStyle& st);
    std::string ellipsize(Canvas& c, const std::string& s, float width, const TextStyle& st);

    bool keyRect(int note, Rect& out) const;
    int noteAtPoint(float x, float y) const;
    void sendMidi(uint8_t status, uint8_t d1, uint8_t d2);
    // The presets of the browser's groups; the search narrows the one shown
    enum PresetGroup { kGroupAll, kGroupFavourites, kGroupRecent, kGroupOwn, kGroupKinds, kNumGroups = kGroupKinds + kNumKinds };
    std::vector<int> presetsIn(int group) const;
    std::vector<int> visiblePresets() const;
    static const char* groupName(int group);
    void loadPresetAt(int index);
    void stepPreset(int direction);
    void randomPreset();
    void showSelectedPreset();
    void openSave(bool rename);
    void confirmSave();
    Rect presetListRect() const;
    void runMenuAction(int action);
    uint64_t stateHash() const;
    // Parts of the editor that change on their own while sound plays, each with its own hash,
    // so a meter moving repaints the meter and not the window
    static constexpr int kNumLiveRegions = 3;
    void liveRegions(Rect rects[kNumLiveRegions], uint64_t hashes[kNumLiveRegions]) const;
    static bool overlaps(const Rect& a, const Rect& b) { return a.x < b.maxX() && b.x < a.maxX() && a.y < b.maxY() && b.y < a.maxY(); }

    PhsSynthEngine* engine_;
    EditorHost host_;

    std::vector<Knob> knobs_;
    std::vector<Panel> panels_;
    std::vector<Choice> choices_;
    Rect instrumentTiles_[kNumKinds]{};
    int laidOutFor_ = -1;
    bool mixing_ = false; // the user is putting a hybrid together, from the preset loaded then
    int mixingPreset_ = -1;
    Rect presetPrev_{}, presetBox_{}, presetNext_{}, saveBtn_{}, undoBtn_{}, redoBtn_{}, midiBtn_{}, aboutBtn_{};
    // One note of the instrument as it is set, played out of hearing for its picture
    Rect noteView_{};
    std::unique_ptr<PhsVoice> noteVoice_;
    std::array<float, kNumParams> noteParams_{};
    std::vector<float> noteWave_;
    static constexpr int kNotePts = 150;
    float noteSpec_[kNotePts]{};
    Rect performance_{}, pedal_{}, pitchWheel_{}, modWheel_{}, keyboard_{}, easyArea_{};
    // The four Easy knobs, in the performance strip on every page
    std::vector<Knob> easyKnobs_;
    int draggedEasyKnob_ = -1;
    float effParams_[kNumParams]{};  // the parameters after the Easy knobs (refreshed every draw)
    bool easyShifted_ = false;
    struct Toggle { uint32_t paramId; Rect rect; const char* label; };
    std::vector<Toggle> panelToggles_; // Sound page panel headers (fixed by the layout)
    std::vector<Toggle> toggles_;      // the other pages' switches (rebuilt as they draw)

    // Preset browser: groups on the left, their presets on the right; typing filters the list
    bool browserOpen_ = false;
    Rect browserRect_{}, browserClose_{}, browserSave_{}, browserDelete_{}, browserRename_{}, browserRandom_{}, groupRects_[kNumGroups]{}, searchRect_{};
    int group_ = kGroupAll;
    int lastClickedPreset_ = -1;
    std::string search_;
    int listScroll_ = 0;
    int selectedPreset_ = -1;

    // Save-name dialog
    bool saveOpen_ = false, renaming_ = false;
    std::string saveNote_;
    std::string saveName_;
    Rect saveRect_{}, saveOk_{}, saveCancel_{}, saveClose_{};

    // About
    bool aboutOpen_ = false;
    Rect aboutRect_{}, aboutClose_{}, aboutLinks_[4]{};

    // Modulation & expression panel
    struct Stepper { uint32_t paramId; Rect rect; };
    struct Slider { uint32_t paramId; Rect rect; };
    // In the order of the signal, then what moves and plays it
    enum Page { kPageSound, kPageFx, kPageSpace, kPageEq, kPageDynamics, kPageMod, kPageLab, kPageKeys, kPagePlay, kNumPages };
    static constexpr float kPageTabWidths[kNumPages] = {72.0f, 50.0f, 66.0f, 46.0f, 88.0f, 56.0f, 50.0f, 56.0f, 56.0f};
    int page_ = kPageSound;
    Rect pageTabs_[kNumPages]{};
    float pageBarY_ = 640.0f;
    std::vector<Knob> modKnobs_;
    std::vector<Stepper> modSteppers_;
    std::vector<Slider> modSliders_;

    // Dropdown list for stepped parameters (modulation sources and targets, cabinets, sync divisions...)
    bool listOpen_ = false;
    uint32_t listParam_ = 0;
    Rect listRect_{}, listAnchor_{};
    int listCols_ = 1, listRows_ = 1;
    float listColW_ = 150.0f;

    // Mastering EQ: selected band, the node being dragged, the plot area and the analyser's smoothed spectrum
    int eqSel_ = 0, eqDragBand_ = -1;
    Rect eqPlot_{};
    Rect eqNodes_[4]{};
    static constexpr int kSpecPts = 220;
    float eqSpec_[kSpecPts]{};
    int draggedModKnob_ = -1;
    int draggedSlider_ = -1;

    // Knob context menu
    bool menuOpen_ = false;
    Rect menuRect_{};
    uint32_t menuParam_ = 0;
    std::vector<MenuItem> menuItems_;

    // Keys page: the field shown, the plot being painted and the last key touched by the drag
    int keyField_ = 0, paintNote_ = -1;
    bool painting_ = false, paintZero_ = false;
    float paintValue_ = 0.0f;
    Rect keyPlot_{}, keyTabs_[4]{}, keyReset_{}, velLearn_{};
    std::string velMessage_;

    // Space page: the user's own cabinet
    Rect irLoad_{}, irRemove_{};
    std::string irError_;
    uint32_t irCurveFor_ = 0xFFFFFFFFu;
    float irCurve_[241]{};

    // Play page: tuning list and zoom
    std::vector<TuningEntry> tunings_;
    std::string tuningError_;
    Rect tunePrev_{}, tuneNext_{}, tuneBox_{}, tuneLoad_{}, tuneFolder_{}, zoomPrev_{}, zoomNext_{};
    // Custom tuning: the cents chart's bars are dragged up and down
    Rect tunePlot_{};
    float tuneBarX0_ = 0.0f, tuneBarW_ = 1.0f, tuneMid_ = 0.0f, tuneSpan_ = 1.0f;
    int tuneDragPc_ = -1;
    float zoom_ = 1.0f;

    // A/B compare: two snapshots of every parameter, one of them live
    Rect abRects_[3]{};                 // A, B, copy to the other
    std::array<std::array<float, kNumParams>, 2> abStore_{};
    bool abValid_[2] = {false, false};
    int abSlot_ = 0;
    void switchAb(int slot);

    // Pictures' points, rebuilt as they are drawn
    std::vector<Pad> pads_;
    int draggedPad_ = -1;
    float padFromX_ = 0.0f, padFromY_ = 0.0f, padMouseX_ = 0.0f, padMouseY_ = 0.0f;

    // Modulation, refreshed by readModulation(); knobDrawn_ is how each knob was last drawn
    float modDelta_[kNumParams]{}, modUp_[kNumParams]{}, modDown_[kNumParams]{};
    bool modOn_[kNumParams]{};
    int knobDrawn_[kNumParams]{};

    // Help under the mouse
    Tip tip_;
    bool tipReady_ = false, tipShown_ = false;
    double tipSince_ = 0.0;
    float mouseX_ = -1.0f, mouseY_ = -1.0f;

    // Typing a value into a knob or slider
    uint32_t typingParam_ = kNumParams, typeCandidate_ = kNumParams;
    Rect typingRect_{};
    std::string typingText_;
    bool typingFresh_ = false, pressMoved_ = false;
    float pressX_ = 0.0f, pressY_ = 0.0f;
    int draggedWheel_ = -1; // 0 pitch, 1 modulation
    uint32_t scrolled_ = kNumParams;
    double scrolledAt_ = 0.0;

    // Interaction
    int draggedKnob_ = -1;
    float dragStartY_ = 0.0f, dragStartVal_ = 0.0f;
    bool fineDrag_ = false;
    int heldNote_ = -1;
    int lastClickedKnob_ = -1;
    double lastClickTime_ = -1.0;
    uint64_t lastHash_ = 0;
    uint64_t lastLive_[kNumLiveRegions]{};
    Rect drawArea_{0, 0, 1e6f, 1e6f}; // the area the current draw() repaints
    bool forceRedraw_ = true;
};

} // namespace gui
} // namespace phs
