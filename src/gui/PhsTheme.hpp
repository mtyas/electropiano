#pragma once

// The editor's colours and type sizes

#include "PhsCanvas.hpp"

namespace phs::gui {

// -----------------------------------------------------------------------------
// Theme: one neutral graphite palette with a single warm amber accent
// -----------------------------------------------------------------------------
constexpr Color kBgTop       = {0.090f, 0.098f, 0.114f, 1.0f};
constexpr Color kBgBottom    = {0.055f, 0.060f, 0.071f, 1.0f};
constexpr Color kHeaderBg    = {0.043f, 0.047f, 0.055f, 1.0f};
constexpr Color kPanelBg     = {0.110f, 0.118f, 0.137f, 1.0f};
constexpr Color kPanelTop    = {0.122f, 0.130f, 0.151f, 1.0f};
constexpr Color kPanelBorder = {0.190f, 0.204f, 0.231f, 1.0f};
constexpr Color kInsetBg     = {0.035f, 0.039f, 0.047f, 1.0f};
constexpr Color kHairline    = {0.160f, 0.172f, 0.196f, 1.0f};
constexpr Color kTextPrimary = {0.900f, 0.910f, 0.925f, 1.0f};
constexpr Color kTextMuted   = {0.625f, 0.648f, 0.685f, 1.0f};
constexpr Color kTextDim     = {0.505f, 0.527f, 0.565f, 1.0f};
constexpr Color kAccent      = {0.878f, 0.647f, 0.365f, 1.0f};
// MIDI learn, and everything that moves by itself (modulation, live positions)
constexpr Color kLearn       = {0.478f, 0.725f, 0.878f, 1.0f};
constexpr Color kArcTrack    = {0.070f, 0.075f, 0.090f, 1.0f};
constexpr Color kBlack       = {0.0f, 0.0f, 0.0f, 1.0f};

constexpr TextStyle kBrand{17.0f, Weight::Semibold, -0.2f};
constexpr TextStyle kBrandBy{10.0f, Weight::Medium};
constexpr TextStyle kModelName{8.5f, Weight::Medium, 1.0f};
constexpr TextStyle kSegment{11.0f, Weight::Medium};
constexpr TextStyle kSegmentOn{11.0f, Weight::Semibold};
constexpr TextStyle kPresetName{11.5f, Weight::Medium};
constexpr TextStyle kButton{10.0f, Weight::Semibold, 0.4f};
constexpr TextStyle kPanelTitle{9.5f, Weight::Semibold, 1.0f};
constexpr TextStyle kKnobLabel{10.5f, Weight::Medium};
constexpr TextStyle kKnobValue{10.0f, Weight::Medium, 0.0f, true};
constexpr TextStyle kLearning{8.5f, Weight::Semibold, 0.8f};
constexpr TextStyle kCcTag{7.5f, Weight::Semibold, 0.3f};
constexpr TextStyle kSustain{8.0f, Weight::Semibold, 0.8f};
constexpr TextStyle kWheelLabel{7.5f, Weight::Semibold, 0.6f};
constexpr TextStyle kStripOption{10.5f, Weight::Medium};
constexpr TextStyle kStripOptionOn{10.5f, Weight::Semibold};
constexpr TextStyle kModalTitle{15.0f, Weight::Semibold};
constexpr TextStyle kListItem{11.5f, Weight::Regular};
constexpr TextStyle kListItemOn{11.5f, Weight::Semibold};
constexpr TextStyle kModalButton{11.0f, Weight::Medium};
constexpr TextStyle kAboutBy{10.5f, Weight::Medium};
constexpr TextStyle kAboutHead{11.5f, Weight::Semibold};
constexpr TextStyle kAboutBody{10.5f, Weight::Regular};
constexpr TextStyle kLinkTitle{10.5f, Weight::Semibold};
constexpr TextStyle kLinkSub{9.5f, Weight::Regular};
constexpr TextStyle kTextField{12.0f, Weight::Regular};

constexpr float kArcInset = 5.5f; // value arc sits this far outside the knob body
constexpr Color kBandColor[4] = {kLearn, {0.565f, 0.745f, 0.600f, 1.0f}, kAccent, {0.816f, 0.553f, 0.620f, 1.0f}};

constexpr float kPi = 3.14159265358979f;

} // namespace phs::gui
