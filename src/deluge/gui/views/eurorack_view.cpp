/*
 * Copyright © 2026 The Deluge Firmware contributors
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "gui/views/manual_view.h"
#include "gui/views/eurorack_view.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/ui/ui.h"
#include "gui/views/chaos_view.h"
#include "gui/views/euclidean_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/crossmod_view.h"
#include "gui/views/billiards_view.h"
#include "gui/views/kuramoto_view.h"
#include "gui/views/marbles_view.h"
#include "gui/views/sandpile_view.h"
#include "gui/views/neurons_view.h"
#include "gui/views/rungler_view.h"
#include "gui/views/turing_view.h"
#include "gui/views/view.h"
#include "gui/views/voice_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/clip/clip.h"
#include "model/scale/preset_scales.h"
#include "model/song/song.h"
#include "util/functions.h"
#include "processing/engines/chaos_runner.h"
#include "processing/engines/cv_engine.h"
#include "processing/engines/billiards_runner.h"
#include "processing/engines/kuramoto_runner.h"
#include "processing/engines/marbles_runner.h"
#include "processing/engines/sandpile_runner.h"
#include "processing/engines/neurons_runner.h"
#include "processing/engines/rungler_runner.h"
#include "processing/engines/turing_runner.h"
#include "processing/engines/voice_runner.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace deluge;
using namespace gui;

EurorackView eurorackView{};

namespace {

enum Owner : uint8_t { EUCLID, CHAOS, TURING, VOICE, MARBLES, RUNGLER, NEURONS, KURAMOTO, BILLIARDS, SANDPILE, SYSTEM, kNumOwners = SYSTEM };

constexpr int32_t kNumGates = 4;
constexpr int32_t kNumCVs = 2;
constexpr int32_t kNumOutputs = kNumGates + kNumCVs;
constexpr int32_t kMeterStart = kNumOwners + 1;
constexpr int32_t kMeterWidth = kDisplayWidth - kMeterStart;
constexpr int32_t kHoldMs = 120;

const RGB kOwnerColour[kNumOwners] = {RGB{230, 230, 230}, RGB{200, 40, 255}, RGB{30, 220, 40}, RGB{255, 40, 110}, RGB{40, 160, 255}, RGB{255, 140, 40}, RGB{40, 220, 200}, RGB{240, 230, 50}, RGB{255, 120, 120}, RGB{225, 185, 105}};
const RGB kSystemColour{60, 60, 60};

char const* const kOwnerNames[kNumOwners] = {"Euclid", "Chaos", "Turing", "Voice", "Marbles", "Rungler", "Neurons", "Kuramoto", "Billiards", "Sandpile"};

/// Output index 0-3 are gates 1-4, 4-5 are CV 1-2
/// Rows from the top: gate 1, CV 1, gap, gate 2, CV 2, gap, gate 3, gate 4 (-1 is a gap)
constexpr int32_t kOutputAtRow[kDisplayHeight] = {3, 2, -1, 5, 1, -1, 4, 0}; // indexed by y, y = 0 is the bottom

int32_t outputForRow(int32_t y) {
	return (y >= 0 && y < kDisplayHeight) ? kOutputAtRow[y] : -1;
}

bool isGate(int32_t output) {
	return output < kNumGates;
}

int32_t channelOf(int32_t output) {
	return isGate(output) ? output : output - kNumGates;
}

/// Gates set to the run or clock signal belong to the system
bool isSystemGate(int32_t gate) {
	return cvEngine.gateChannels[gate].mode == GateType::SPECIAL;
}

/// Who drives an output, as recorded by the CV engine
Owner ownerOf(int32_t output) {
	int32_t channel = channelOf(output);
	if (isGate(output) && isSystemGate(channel)) {
		return SYSTEM;
	}
	switch (isGate(output) ? cvEngine.gateOwner(channel) : cvEngine.cvOwner(channel)) {
	case deluge::owners::Owner::CHAOS:
		return CHAOS;
	case deluge::owners::Owner::TURING:
		return TURING;
	case deluge::owners::Owner::VOICE:
		return VOICE;
	case deluge::owners::Owner::MARBLES:
		return MARBLES;
	case deluge::owners::Owner::RUNGLER:
		return RUNGLER;
	case deluge::owners::Owner::NEURONS:
		return NEURONS;
	case deluge::owners::Owner::KURAMOTO:
		return KURAMOTO;
	case deluge::owners::Owner::BILLIARDS:
		return BILLIARDS;
	case deluge::owners::Owner::SANDPILE:
		return SANDPILE;
	default:
		return EUCLID;
	}
}

/// Turing and voice use a CV and gate pair, so only channels 1 and 2 can have them
bool canOwn(int32_t output, Owner owner) {
	if (isGate(output) && isSystemGate(channelOf(output))) {
		return false;
	}
	if (owner == TURING || owner == VOICE) {
		return channelOf(output) < kNumCVs;
	}
	if (owner == CHAOS && !isGate(output)) {
		return channelOf(output) < deluge::chaos::kNumCVOutputs;
	}
	return true;
}

bool isMuted(int32_t output) {
	uint8_t mask = isGate(output) ? cvEngine.getMutedGates() : cvEngine.getMutedCV();
	return mask & (1 << channelOf(output));
}

} // namespace

bool EurorackView::opened() {
	focusRegained();
	return true;
}

void EurorackView::focusRegained() {
	// The save and load browsers blink these; whoever they return to has to switch them off
	indicator_leds::setLedState(IndicatorLED::SAVE, false);
	indicator_leds::setLedState(IndicatorLED::LOAD, false);
	indicator_leds::setLedState(IndicatorLED::BACK, false);
	PadLEDs::clearTickSquares();
	lastSignature_ = 0xFFFFFFFF;

	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		display->setScrollingText("EURORACK");
	}
	uiNeedsRendering(this);
}

void EurorackView::graphicsRoutine() {
	// Redraw when an owner changes, a gate changes (or just pulsed), or a CV bar moves a step
	uint32_t signature = 0;
	for (int32_t output = 0; output < kNumOutputs; output++) {
		signature = signature * 31 + ownerOf(output);
		signature = signature * 2 + (isMuted(output) ? 1 : 0);
		signature = signature * 2 + ((!isGate(output) && (cvEngine.getQuantisedCV() & (1 << channelOf(output)))) ? 1 : 0);
		int32_t channel = channelOf(output);
		if (isGate(output)) {
			bool on = cvEngine.gateChannels[channel].on;
			bool recent = cvEngine.gateRecentlyOn(channel, kHoldMs);
			signature = signature * 3 + (on ? 2 : (recent ? 1 : 0));
		}
		else {
			signature = signature * 13 + cvEngine.getLastVoltageCode(channel) * kMeterWidth / 65521;
		}
	}
	if (signature != lastSignature_) {
		lastSignature_ = signature;
		uiNeedsRendering(this);
	}
}

bool EurorackView::renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                  uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) {
	if (!image) {
		return true;
	}
	PadLEDs::renderingLock = true;

	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (!(whichRows & (1 << y))) {
			continue;
		}
		std::fill(image[y], image[y] + kDisplayWidth, colours::black);
		if (occupancyMask) {
			memset(occupancyMask[y], 64, kDisplayWidth);
		}

		int32_t output = outputForRow(y);
		if (output >= 0) {
			Owner owner = ownerOf(output);
			RGB ownerColour = owner == SYSTEM ? kSystemColour : kOwnerColour[owner];

			// who drives it: the current owner bright, the others a faint tint of their colour, unavailable ones dark
			for (int32_t o = 0; o < kNumOwners; o++) {
				if (!canOwn(output, static_cast<Owner>(o))) {
					continue;
				}
				image[y][o] = (o == owner) ? kOwnerColour[o] : kOwnerColour[o].transform([](uint8_t v) { return v / 12; });
			}
			if (owner == SYSTEM) {
				image[y][0] = kSystemColour;
			}

			int32_t channel = channelOf(output);
			if (isGate(output)) {
				bool on = cvEngine.gateChannels[channel].on && !isMuted(output);
				bool recent = cvEngine.gateRecentlyOn(channel, kHoldMs);
				RGB c = on ? ownerColour : (recent ? ownerColour.transform([](uint8_t v) { return v / 3; })
				                                   : ownerColour.transform([](uint8_t v) { return v / 20; }));
				for (int32_t x = kMeterStart; x < kDisplayWidth; x++) {
					image[y][x] = c;
				}
			}
			else {
				// the quantiser switch sits in the gap column
				bool quantised = cvEngine.getQuantisedCV() & (1 << channel);
				image[y][kNumOwners] = quantised ? RGB{255, 170, 0} : RGB{255, 170, 0}.transform([](uint8_t v) { return v / 14; });
				int32_t lit = (cvEngine.getLastVoltageCode(channel) * kMeterWidth + 32760) / 65520;
				lit = std::max<int32_t>(0, std::min<int32_t>(lit, kMeterWidth));
				for (int32_t x = 0; x < kMeterWidth; x++) {
					image[y][kMeterStart + x] =
					    (x < lit) ? ownerColour : ownerColour.transform([](uint8_t v) { return v / 20; });
				}
			}
		}
	}

	PadLEDs::renderingLock = false;
	return true;
}

bool EurorackView::renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
                                 uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!image) {
		return true;
	}
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		if (!(whichRows & (1 << y))) {
			continue;
		}
		std::fill(image[y] + kDisplayWidth, image[y] + kDisplayWidth + kSideBarWidth, colours::black);
		// mute pad (the usual mute column): green = sounding, red = muted
		int32_t output = outputForRow(y);
		if (output >= 0 && ownerOf(output) != SYSTEM) {
			image[y][kDisplayWidth] = isMuted(output) ? RGB{255, 0, 0} : RGB{0, 90, 0};
		}
		if (occupancyMask) {
			memset(occupancyMask[y] + kDisplayWidth, 0, kSideBarWidth);
		}
	}
	return true;
}

void EurorackView::renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) {
#if OLED_MAIN_HEIGHT_PIXELS == 64
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 6;
#else
	int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 1;
#endif
	canvas.drawStringCentred("Eurorack", yPos, kTextSpacingX, kTextSpacingY);
	yPos += 12;

	// "G1 Euclid  G2 Chaos" in two lines, then the CVs
	for (int32_t pair = 0; pair < 3; pair++) {
		char text[48];
		char* end = text;
		for (int32_t k = 0; k < 2; k++) {
			int32_t output = pair * 2 + k;
			if (k) {
				end += snprintf(end, 8, "  ");
			}
			Owner owner = ownerOf(output);
			end += snprintf(end, 20, "%s%d %s", isGate(output) ? "G" : "CV", static_cast<int>(channelOf(output) + 1),
			                owner == SYSTEM ? "Sys" : kOwnerNames[owner]);
		}
		canvas.drawStringCentred(text, yPos, kTextSpacingX, kTextSpacingY);
		yPos += 10;
	}
}

ActionResult EurorackView::padAction(int32_t x, int32_t y, int32_t velocity) {
	if (!velocity) {
		return ActionResult::DEALT_WITH;
	}
	// The mute column toggles the mute of that output
	if (x == kDisplayWidth) {
		int32_t output = outputForRow(y);
		if (output >= 0 && ownerOf(output) != SYSTEM) {
			int32_t channel = channelOf(output);
			bool muted = !isMuted(output);
			if (isGate(output)) {
				uint8_t m = cvEngine.getMutedGates();
				cvEngine.setMutedGates(muted ? (m | (1 << channel)) : (m & ~(1 << channel)));
			}
			else {
				uint8_t m = cvEngine.getMutedCV();
				cvEngine.setMutedCV(muted ? (m | (1 << channel)) : (m & ~(1 << channel)));
			}
			char text[40];
			snprintf(text, sizeof(text), "%s%d %s", isGate(output) ? "Gate " : "CV ", static_cast<int>(channel + 1),
			         muted ? "muted" : "on");
			showNotice(text);
			uiNeedsRendering(this);
		}
		return ActionResult::DEALT_WITH;
	}
	// The gap column of a CV row switches its quantiser
	if (x == kNumOwners) {
		int32_t output = outputForRow(y);
		if (output >= kNumGates) {
			int32_t channel = channelOf(output);
			uint8_t q = cvEngine.getQuantisedCV() ^ (1 << channel);
			cvEngine.setQuantisedCV(q);
			char text[40];
			snprintf(text, sizeof(text), "CV %d quant %s", static_cast<int>(channel + 1), (q >> channel) & 1 ? "on" : "off");
			showNotice(text);
			uiNeedsRendering(this);
		}
		return ActionResult::DEALT_WITH;
	}
	// Tapping the meter part of a row opens the feature that drives that output
	if (x >= kNumOwners + 1 && x < kDisplayWidth) {
		return openOwnerOfRow(y);
	}
	if (x >= kNumOwners) {
		return ActionResult::DEALT_WITH;
	}
	// SHIFT + an owner pad opens that generator's view without giving it anything
	if (Buttons::isShiftButtonPressed() && x != EUCLID && outputForRow(y) >= 0) {
		if (!getCurrentClip()) {
			showNotice("Open a clip first");
			return ActionResult::DEALT_WITH;
		}
		UI* target = nullptr;
		switch (static_cast<Owner>(x)) {
		case CHAOS:
			target = &chaosView;
			break;
		case TURING:
			target = &turingView;
			break;
		case VOICE:
			target = &voiceView;
			break;
		case MARBLES:
			target = &marblesView;
			break;
		case RUNGLER:
			target = &runglerView;
			break;
		case NEURONS:
			target = &neuronsView;
			break;
		case KURAMOTO:
			target = &kuramotoView;
			break;
		case BILLIARDS:
			target = &billiardsView;
			break;
		case SANDPILE:
			target = &sandpileView;
			break;
		default:
			break;
		}
		if (target) {
			display->cancelPopup();
			openedFromHere_ = true;
			changeRootUI(target);
		}
		return ActionResult::DEALT_WITH;
	}
	int32_t output = outputForRow(y);
	if (output < 0 || !canOwn(output, static_cast<Owner>(x))) {
		return ActionResult::DEALT_WITH;
	}
	auto owner = static_cast<Owner>(x);
	int32_t channel = channelOf(output);
	namespace chaos = deluge::chaos::runner;

	if (ownerOf(output) != owner) {
		// First take the output away from whatever has it. A generator that holds a CV and gate pair (Turing, voice)
		// lets go of both halves, and every generator is told through the CV engine.
		cvEngine.releaseOutputs(isGate(output) ? 0 : (1 << channel), isGate(output) ? (1 << channel) : 0);

		switch (owner) {
		case CHAOS:
			if (isGate(output)) {
				chaos::setGateChaos(channel, true);
			}
			else {
				chaos::setCVChaos(channel, true);
			}
			break;
		case TURING:
			deluge::turing::runner::setChannel(channel);
			break;
		case VOICE:
			deluge::voice::runner::setChannel(channel);
			break;
		case SANDPILE:
			if (isGate(output)) {
				deluge::sandpile::runner::setGateSandpile(channel, true);
			}
			else {
				deluge::sandpile::runner::setCVSandpile(channel, true);
			}
			break;
		case BILLIARDS:
			if (isGate(output)) {
				deluge::billiards::runner::setGateBilliards(channel, true);
			}
			else {
				deluge::billiards::runner::setCVBilliards(channel, true);
			}
			break;
		case KURAMOTO:
			if (isGate(output)) {
				deluge::kuramoto::runner::setGateKuramoto(channel, true);
			}
			else {
				deluge::kuramoto::runner::setCVKuramoto(channel, true);
			}
			break;
		case NEURONS:
			if (isGate(output)) {
				deluge::neurons::runner::setGateNeurons(channel, true);
			}
			else {
				deluge::neurons::runner::setCVNeurons(channel, true);
			}
			break;
		case RUNGLER:
			if (isGate(output)) {
				deluge::rungler::runner::setGateRungler(channel, true);
			}
			else {
				deluge::rungler::runner::setCVRungler(channel, true);
			}
			break;
		case MARBLES:
			if (isGate(output)) {
				deluge::marbles::runner::setGateMarbles(channel, true);
			}
			else {
				deluge::marbles::runner::setCVMarbles(channel, true);
			}
			break;
		default:
			break;
		}
	}

	char text[40];
	snprintf(text, sizeof(text), "%s%d %s", isGate(output) ? "Gate " : "CV ", static_cast<int>(channel + 1),
	         kOwnerNames[owner]);
	if (display->haveOLED()) {
		display->popupTextTemporary(text);
		renderUIsForOled();
	}
	else {
		display->setScrollingText(text);
	}
	uiNeedsRendering(this);
	return ActionResult::DEALT_WITH;
}

ActionResult EurorackView::buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) {
	using namespace deluge::hid::button;

	if (b == BACK || (b == CV && Buttons::isShiftButtonPressed())) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			display->cancelPopup();
			changeRootUI(returnTo_ ? returnTo_ : static_cast<UI*>(&sessionView));
		}
		return ActionResult::DEALT_WITH;
	}

	// KIT opens the Euclidean view, turning the current clip into a Kit first if it isn't one
	if (b == KIT) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			Clip* clip = getCurrentClip();
			if (!clip || clip->type != ClipType::INSTRUMENT) {
				showNotice("Open a clip first");
				return ActionResult::DEALT_WITH;
			}
			display->cancelPopup();
			// Go through the clip view, which knows how to turn the clip into a Kit and then opens the Euclidean view
			openedFromHere_ = true;
			changeRootUI(&instrumentClipView);
			instrumentClipView.openEuclidean();
		}
		return ActionResult::DEALT_WITH;
	}

	// The generator views are built around a clip, so they need one
	if (b == CV || b == KEYBOARD || b == MIDI) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			if (!getCurrentClip()) {
				showNotice("Open a clip first");
				return ActionResult::DEALT_WITH;
			}
			display->cancelPopup();
			openedFromHere_ = true;
			changeRootUI(b == CV ? static_cast<UI*>(&chaosView)
			                     : (b == KEYBOARD ? static_cast<UI*>(&turingView) : static_cast<UI*>(&voiceView)));
		}
		return ActionResult::DEALT_WITH;
	}

	// SYNTH opens the manual gate and CV trigger view
	if (b == SYNTH) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			if (!getCurrentClip()) {
				showNotice("Open a clip first");
				return ActionResult::DEALT_WITH;
			}
			display->cancelPopup();
			openedFromHere_ = true;
			changeRootUI(&manualView);
		}
		return ActionResult::DEALT_WITH;
	}

	// Pressing the select encoder opens the cross-modulation routes
	if (b == SELECT_ENC) {
		if (on) {
			if (inCardRoutine) {
				return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
			}
			if (!getCurrentClip()) {
				showNotice("Open a clip first");
				return ActionResult::DEALT_WITH;
			}
			display->cancelPopup();
			openedFromHere_ = true;
			changeRootUI(&crossmodView);
		}
		return ActionResult::DEALT_WITH;
	}

	// Save and load are handled by the common view code, which opens the save/load browsers
	if (b == SAVE || b == LOAD) {
		return view.buttonAction(b, on, inCardRoutine);
	}

	return UI::buttonAction(b, on, inCardRoutine);
}

ActionResult EurorackView::openOwnerOfRow(int32_t y) {
	int32_t output = outputForRow(y);
	if (output < 0) {
		return ActionResult::DEALT_WITH;
	}
	if (!getCurrentClip()) {
		showNotice("Open a clip first");
		return ActionResult::DEALT_WITH;
	}
	UI* target = nullptr;
	switch (ownerOf(output)) {
	case TURING:
		target = &turingView;
		break;
	case VOICE:
		target = &voiceView;
		break;
	case MARBLES:
		target = &marblesView;
		break;
	case RUNGLER:
		target = &runglerView;
		break;
	case NEURONS:
		target = &neuronsView;
		break;
	case KURAMOTO:
		target = &kuramotoView;
		break;
	case BILLIARDS:
		target = &billiardsView;
		break;
	case SANDPILE:
		target = &sandpileView;
		break;
	case CHAOS:
		target = &chaosView;
		break;
	default:
		break;
	}
	if (target) {
		display->cancelPopup();
		openedFromHere_ = true;
		changeRootUI(target);
		return ActionResult::DEALT_WITH;
	}
	// Euclid (or unassigned) opens the Euclidean view, which needs a Kit clip
	if (getCurrentClip()->type != ClipType::INSTRUMENT) {
		showNotice("Open a clip first");
		return ActionResult::DEALT_WITH;
	}
	display->cancelPopup();
	openedFromHere_ = true;
	changeRootUI(&instrumentClipView);
	instrumentClipView.openEuclidean();
	return ActionResult::DEALT_WITH;
}

/// Says the song's key: the root note and (on 7-segment, scrolling) the scale
void EurorackView::showKey() {
	if (display->haveOLED()) {
		currentSong->displayCurrentRootNoteAndScaleName();
		return;
	}
	char text[48];
	char noteName[5];
	int32_t isNatural = 1;
	noteCodeToString(currentSong->key.rootNote, noteName, &isNatural, false);
	snprintf(text, sizeof(text), "%s %s", noteName, getScaleName(currentSong->getCurrentScale()));
	display->setScrollingText(text);
}

ActionResult EurorackView::horizontalEncoderAction(int32_t offset) {
	if (currentSong == nullptr) {
		return ActionResult::DEALT_WITH;
	}
	int32_t root = mod(currentSong->key.rootNote + (offset > 0 ? 1 : -1), 12);
	currentSong->setRootNote(root);
	char text[8];
	char noteName[5];
	int32_t isNatural = 1;
	noteCodeToString(currentSong->key.rootNote, noteName, &isNatural, false);
	snprintf(text, sizeof(text), "%s", noteName);
	if (display->haveOLED()) {
		showKey();
	}
	else {
		display->displayPopup(text); // 7-segment: just the note, so it can be turned quickly
	}
	return ActionResult::DEALT_WITH;
}

ActionResult EurorackView::verticalEncoderAction(int32_t offset, bool inCardRoutine) {
	if (inCardRoutine) {
		return ActionResult::REMIND_ME_OUTSIDE_CARD_ROUTINE;
	}
	if (currentSong == nullptr) {
		return ActionResult::DEALT_WITH;
	}
	// Steps to the next (or previous) scale that fits the notes already in the song; the user scale comes last
	int32_t dir = offset > 0 ? 1 : -1;
	int32_t scale = currentSong->getCurrentScale();
	if (scale >= NUM_PRESET_SCALES + 1) {
		scale = dir > 0 ? -1 : NUM_PRESET_SCALES + 1; // a scale that isn't one of the presets: start from the end
	}
	for (int32_t tries = 0; tries <= NUM_PRESET_SCALES; tries++) {
		scale = mod(scale + dir, NUM_PRESET_SCALES + 1);
		if (scale != NUM_PRESET_SCALES && currentSong->disabledPresetScales[scale]) {
			continue;
		}
		if (currentSong->setScale(static_cast<Scale>(scale)) != NO_SCALE) {
			break;
		}
	}
	showKey();
	return ActionResult::DEALT_WITH;
}

void EurorackView::showNotice(char const* text) {
	if (display->haveOLED()) {
		display->popupTextTemporary(text);
	}
	else {
		display->setScrollingText(text);
	}
}
