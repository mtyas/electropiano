#pragma once

// One plain sentence for every control, shown when the mouse rests on it.

#include "../dsp/PhsParameters.hpp"

namespace phs::gui {

inline const char* helpFor(uint32_t id) {
    if (id >= kFirstModSlotParam && id < kFirstModSlotParam + 3u * kNumModSlots) {
        switch ((id - kFirstModSlotParam) % 3) {
            case 0: return "What moves the target: an LFO, the modulation wheel, pressure, velocity, the key, the loudness or a random value.";
            case 1: return "The knob this slot moves. It shows a blue ring while it is being moved.";
            default: return "How far the target is moved, and in which direction.";
        }
    }
    switch (id) {
        case kParamHammerHardness: return "The hammer tip, from soft felt to hard rubber: harder is brighter.";
        case kParamHammerHysteresis: return "How much of the strike the hammer's cushion swallows: more is rounder and softer.";
        case kParamStrikePosition: return "Where along the tine the hammer lands.";
        case kParamTineDecay: return "How long a held note rings, at middle C.";
        case kParamTineBell: return "The bell-like overtones at the start of a note.";
        case kParamToneBarCoupling: return "How strongly the tone bar (or the reed's solder) shapes the body of the note.";
        case kParamKeyNoise: return "The thump of the key and hammer.";
        case kParamVelocityCurve: return "How the piano answers your touch: lower for a light keyboard, higher for a heavy one.";
        case kParamPickupDistance: return "How close the pickup sits: closer is louder and barks more.";
        case kParamPickupSymmetry: return "The pickup's height against the tine: from a clear fundamental to a hollow octave.";
        case kParamPickupResonance: return "The pickup's own resonance: how much edge the top end has.";
        case kParamPreampDrive: return "How hard the amplifier is pushed.";
        case kParamBassBoost: return "The amplifier's bass control.";
        case kParamTrebleBoost: return "The amplifier's treble control.";
        case kParamTremoloDepth: return "Depth of the tremolo. The modulation wheel adds more.";
        case kParamTremoloRate: return "Speed of the tremolo. Tempo sync is on the Mod page.";
        case kParamCabinet: return "Character of the speaker; with a miked cabinet, how hard it is driven.";
        case kParamWahAmount: return "How much of the envelope filter you hear, and how far it sweeps.";
        case kParamWahSens: return "How easily your playing opens the filter.";
        case kParamWahFreq: return "Where the filter rests before a note opens it.";
        case kParamWahReso: return "How sharp the filter's peak is.";
        case kParamWahRelease: return "How fast the filter falls back after a note.";
        case kParamWahMode: return "The kind of filter.";
        case kParamWahDir: return "Whether playing harder sweeps the filter up or down.";
        case kParamPhaserMix: return "How much of the phaser you hear.";
        case kParamPhaserRate: return "Speed of the phaser's sweep.";
        case kParamPhaserDepth: return "How far the notches travel.";
        case kParamPhaserCenter: return "The middle of the sweep.";
        case kParamPhaserFeedback: return "Below zero hollows the sound, above zero makes it sing.";
        case kParamPhaserStages: return "More stages, more notches.";
        case kParamPhaserSpread: return "How far the right side runs behind the left.";
        case kParamChorusMix: return "How much of the chorus you hear.";
        case kParamChorusRate: return "Speed of the chorus.";
        case kParamChorusDepth: return "How far the delays move.";
        case kParamChorusDelay: return "Short delays flange, long ones double the sound.";
        case kParamChorusWidth: return "How wide the chorus spreads.";
        case kParamChorusMode: return "Two delays, or three that follow each other.";
        case kParamDelayMix: return "Level of the echoes.";
        case kParamDelayTime: return "Time between the echoes. With Sync on, the tempo sets it.";
        case kParamDelayFeedback: return "How slowly the echoes die away.";
        case kParamReverbMix: return "How much reverb you hear.";
        case kParamReverbDecay: return "How long the reverb rings.";
        case kParamReverbPreDelay: return "A gap before the reverb, which keeps the attack clear.";
        case kParamReverbType: return "The kind of room, spring or plate.";
        case kParamMasterVolume: return "The output level.";
        case kParamMpeMode: return "For keyboards that bend and press every note on its own.";
        case kParamBendRange: return "How far the pitch wheel, or a note's own bend, reaches.";
        case kParamPressureAmt: return "How much pressing a held key moves the pickup closer.";
        case kParamSlideAmt: return "How much sliding along a key opens the tone.";
        case kParamQuality: return "Oversampling of the amplifier: cleaner when it is driven hard, for a little more CPU.";
        case kParamTremSync: case kParamPhaserSync: case kParamEchoSync:
        case kParamLfo1Sync: case kParamLfo2Sync: return "Locks the speed to the song's tempo.";
        case kParamLfo1Rate: case kParamLfo2Rate: return "Speed of the LFO. At the top it reaches the notes' own pitch.";
        case kParamLfo1Shape: case kParamLfo2Shape: return "The shape of the movement.";
        case kParamMaterial: return "What the tines are made of: steel, glass or carbon fibre.";
        case kParamPickupCount: return "One to four pickups along the tine.";
        case kParamPickupSpread: return "The distance between the pickups.";
        case kParamGapFmDepth: return "Shakes the pickup at the pitch of the note: shimmer first, then bells.";
        case kParamGapFmRatio: return "The speed of that shaking, as a multiple of the note's pitch.";
        case kParamGapFmExact: return "Exact keeps the ratio on whole steps, for harmonic sounds.";
        case kParamResMorph: return "Blends from this instrument (tine or reed) to the other one.";
        case kParamCabType: return "The speaker cabinet or microphone.";
        case kParamCabMic: return "The microphone in front of the cone's centre (bright) or its edge (dark).";
        case kParamCabDistance: return "How far the microphone stands from the speaker.";
        case kParamCabRoom: return "How much of the room the microphone hears.";
        case kParamCabIrOn: return "Uses the cabinet you loaded instead of the list's.";
        case kParamEqB1Freq: case kParamEqB2Freq: case kParamEqFreq: case kParamEqB4Freq: return "The band's frequency.";
        case kParamEqB1Gain: case kParamEqB2Gain: case kParamEqGain: case kParamEqB4Gain: return "How much the band is lifted or cut.";
        case kParamEqB1Q: case kParamEqB2Q: case kParamEqB3Q: case kParamEqB4Q: return "The band's width: higher is narrower.";
        case kParamEqB1Shelf: case kParamEqB4Shelf: return "A shelf moves everything beyond the frequency, a bell only what lies around it.";
        case kParamCompThresh: return "Sounds above this level are turned down.";
        case kParamCompRatio: return "How strongly they are turned down.";
        case kParamCompAttack: return "How fast the compressor reacts.";
        case kParamCompRelease: return "How fast it lets go.";
        case kParamCompKnee: return "How gradually it begins around the threshold.";
        case kParamCompMakeup: return "Level added after the compressor.";
        case kParamCompHpf: return "Keeps the bass from setting off the compressor.";
        case kParamCompAmount: return "Blends the compressed sound with the original. At 0% the compressor is not heard.";
        case kParamCompDetect: return "Peak reacts to every spike, RMS to the average level.";
        case kParamCompAuto: return "Makes up for the level the compressor takes away.";
        case kParamLimOn: return "Nothing leaves the plugin above the ceiling.";
        case kParamLimCeil: return "The highest level that may leave the plugin.";
        case kParamMasterTune: return "The pitch of the A above middle C.";
        case kParamTranspose: return "Moves the whole keyboard in semitones.";
        case kParamPolyphony: return "How many notes can sound at once.";
        case kParamSympathetic: return "The other tines ringing along, most of all with the pedal down.";
        case kParamCondition: return "From factory-perfect to a well-used piano, with every key a little different.";
        case kParamStereoSpread: return "Low keys to the left, high keys to the right.";
        case kParamWahOn: case kParamPhaserOn: case kParamTremOn: case kParamChorusOn: case kParamEchoOn:
        case kParamReverbOn: case kParamEqOn: case kParamCompOn: return "Switches the effect on or off. Its knobs keep their settings.";
        case kParamEasyDecay: return "Shorter or longer: moves every setting to do with ringing.";
        case kParamEasyTone: return "Darker or brighter: moves every setting to do with tone.";
        case kParamEasyDrive: return "Cleaner or dirtier.";
        case kParamEasyMod: return "Scales all the modulation: none at the left, as set in the middle, double at the right.";
        case kParamModelType: return "The Dyno-My-Piano rebuild: brighter, tighter pickups with more bell. In a hybrid: whose voicing the pickup and hammers take.";
        case kParamResonator: return "What sounds: a Rhodes tine or a Wurlitzer reed.";
        case kParamPickupType: return "What hears it: a magnetic coil, as in a Rhodes, or charged plates, as in a Wurlitzer.";
        case kParamAmpType: return "The Rhodes Suitcase's amplifier, or the circuit of the Wurlitzer 200A. Any instrument can play through either.";
        case kParamKeyboard: return "The instrument: the tines and reeds, a Clavinet, an electric grand or a Pianet.";
        case kParamEra: return "The years of the Rhodes: a woody Mk I, a tighter Mk II, or a Mk V with a long hammer throw and a big, clean bass.";
        case kParamClavPickups: return "The Clavinet's pickup switches. Neck is round, Bridge is thin, and Out of Phase is the hollow funk sound.";
        case kParamClavTone: return "The Clavinet's filter switches: Brilliant and Treble thin the sound out, Medium and Soft round it off.";
        case kParamMute: return "Felt against the strings or reeds: short and woody.";
        case kParamPedalType: return "A stomp box between the instrument and the amplifier.";
        case kParamPedalAmount: return "How hard the pedal drives, or where the wah stands. Good on an expression pedal.";
        case kParamPedalTone: return "The pedal's tone, or how sharp the wah is.";
        case kParamPedalLevel: return "The pedal's output level.";
        case kParamDamperNoise: return "The dampers falling back on the tines.";
        case kParamPedalNoise: return "The thud of the sustain pedal.";
        case kParamMechMain: return "How much of the action's noise goes through the amplifier.";
        case kParamVelLow: return "What your keyboard sends for its softest touch.";
        case kParamVelHigh: return "What your keyboard sends for its hardest touch.";
        default: return "";
    }
}

} // namespace phs::gui
