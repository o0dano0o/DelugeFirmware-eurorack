/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "processing/engines/cv_engine.h"
#include "definitions_cxx.hpp"
#include "hid/display/display.h"
#include "io/debug/log.h"
#include "processing/engines/audio_engine.h"
#include "model/song/song.h"
#include "processing/engines/chaos_runner.h"
#include "processing/engines/marbles_runner.h"
#include "processing/engines/billiards_runner.h"
#include "processing/engines/kuramoto_runner.h"
#include "processing/engines/sandpile_runner.h"
#include "processing/engines/neurons_runner.h"
#include "processing/engines/rungler_runner.h"
#include "processing/engines/crossmod_runner.h"
#include "processing/engines/euclid_evolver.h"
#include "processing/engines/quantiser.h"
#include "processing/engines/turing_runner.h"
#include "processing/engines/voice_runner.h"
#include "util/comparison.h"
#include "util/functions.h"
#include <math.h>
#include <string.h>
// #include <algorithm>
#include "playback/playback_handler.h"

extern "C" {
#include "RZA1/gpio/gpio.h"

#include "RZA1/intc/devdrv_intc.h"
#include "RZA1/oled/oled_low_level.h"
#include "RZA1/rspi/rspi.h"
}

CVEngine cvEngine{};

CVEngine::CVEngine() {
	gateOutputPending = false;
	asapGateOutputPending = false;
	clockOutputPending = false;
	minGateOffTime = 10;
	clockState = false;
	mostRecentSwitchOffTimeOfPendingNoteOn = 0;
}

void CVEngine::init() {
	// As instructed by the AD DAC's datasheet, do the weird "linearity" routine
	/*
	IO::setOutputState(6, 13, 0);
	SPI::send(1, 0b00000101);
	SPI::send(1, 0b00000010); // LIN = 1
	SPI::send(1, 0);
	IO::setOutputState(6, 13, 1);
*/
	if (display->haveOLED()) {
		enqueueCVMessage(SPI_CHANNEL_CV, 0b00000101000000100000000000000000); // LIN = 1
	}
	else {
		R_RSPI_SendBasic32(SPI_CHANNEL_CV, 0b00000101000000100000000000000000); // LIN = 1
	}
	delayMS(10);

	/*
	IO::setOutputState(6, 13, 0);
	SPI::send(1, 0b00000101);
	SPI::send(1, 0b00000000); // LIN = 0
	SPI::send(1, 0);
	IO::setOutputState(6, 13, 1);
	*/
	if (display->haveOLED()) {
		enqueueCVMessage(SPI_CHANNEL_CV, 0b00000101000000000000000000000000); // LIN = 0
	}
	else {
		R_RSPI_SendBasic32(SPI_CHANNEL_CV, 0b00000101000000000000000000000000); // LIN = 0
	}

	for (int32_t i = 0; i < NUM_GATE_CHANNELS; i++) {

		// Setup gate outputs
		setPinAsOutput(gatePort[i], gatePin[i]);
	}

	// Switch all gate "off" to begin with - whatever "off" means
	updateGateOutputs();

	updateClockOutput();
	updateRunOutput();
}

// Gets called even for run and clock
void CVEngine::updateGateOutputs() {
	// clock or run signal
	if (clockOutputPending || asapGateOutputPending) {
		for (int32_t g = NUM_PHYSICAL_CV_CHANNELS; g < NUM_GATE_CHANNELS; g++) {
			physicallySwitchGate(g);
		}
		clockOutputPending = false;
		asapGateOutputPending = false;
	}
	// note or gate on the cv channel - if there's a cv out pending we send the gate after it finishes. This avoids a
	// situation where the cv is delayed for an oled refresh and the gate gets sent first, causing an audible pitch
	// correction
	if (!cvOutPending && gateOutputPending) {
		for (int32_t g = 0; g < NUM_GATE_CHANNELS; g++) {
			physicallySwitchGate(g);
		}
		gateOutputPending = false;
	}
}

// These next two functions get called for run but not clock
void CVEngine::switchGateOff(int32_t channel) {
	gateChannels[channel].on = false;
	physicallySwitchGate(channel);
	gateChannels[channel].timeLastSwitchedOff = AudioEngine::audioSampleTimer;
}

// In the future, it'd be great if manually-auditioned notes could supply doInstantlyIfPossible as true. Currently
// there's no infrastructure for an Instrument to know whether a note is manually auditioned.
void CVEngine::switchGateOn(int32_t channel, int32_t doInstantlyIfPossible) {
	gateChannels[channel].on = true;

	if (doInstantlyIfPossible) {
		uint32_t timeSinceLastSwitchedOff = AudioEngine::audioSampleTimer - gateChannels[channel].timeLastSwitchedOff;
		if (timeSinceLastSwitchedOff >= minGateOffTime * 441) {
			physicallySwitchGate(channel);
			return;
		}
	}

	if (doInstantlyIfPossible) {
		asapGateOutputPending = true;
	}
	else {
		gateOutputPending = true;
	}

	// If this gate was switched off more recently than any previous gate switch-off of a pending note-on, update the
	// running record of that
	if ((int32_t)(gateChannels[channel].timeLastSwitchedOff - mostRecentSwitchOffTimeOfPendingNoteOn) > 0) {
		mostRecentSwitchOffTimeOfPendingNoteOn = gateChannels[channel].timeLastSwitchedOff;
	}
}

// note -32768 means switch "all notes off", or switch on without changing actual CV voltage output
void CVEngine::sendNote(bool on, uint8_t channel, int16_t note) {

	// If this gate channel is reserved for a special purpose, don't do anything
	if (gateChannels[channel].mode == GateType::SPECIAL) {
		return;
	}

	// If chaos is driving this gate, it owns the gate and its CV too
	if (ownedGate_ & (1 << channel)) {
		return;
	}

	// A gate still playing its Euclidean pattern can have its hits thinned by chaos
	if (on && !deluge::chaos::runner::allowNoteOn(channel)) {
		return;
	}
	if (on) {
		deluge::crossmod::runner::noteHit(channel); // lets Euclid hits steer other generators
	}

	// Note-off
	if (!on) {

		// Switch off, unless the note that's playing is a different one (i.e. if a new one had already cut short this
		// one that we're now saying we wanted to stop)
		if (gateChannels[channel].on
		    && (channel >= NUM_PHYSICAL_CV_CHANNELS || note == ALL_NOTES_OFF
		        || cvChannels[channel].noteCurrentlyPlaying == note)) {

			// Physically switch it right now, to get a head-start before it turns back on
			switchGateOff(channel);
		}
	}

	// Note-on
	else {

		int32_t voltage;

		// If it's not a gate-only note-on...
		if (note != ALL_NOTES_OFF && channel < NUM_PHYSICAL_CV_CHANNELS && (ownedCV_ & (1 << channel))) {
			// A generator owns this channel's CV, so only the gate follows the note
			switchGateOn(channel);
		}
		else if (note != ALL_NOTES_OFF) {

			// Calculate the voltage
			voltage = calculateVoltage(note, channel);
			voltage = std::min(voltage, (int32_t)65535);
			voltage = std::max(voltage, (int32_t)0);
			cvOutPending = true;
			sendVoltageOut(channel, voltage);
			switchGateOn(channel); // won't switch before the cv has been updated
		}
		else {
			switchGateOn(channel);
		}

		if (channel < NUM_PHYSICAL_CV_CHANNELS) {
			cvChannels[channel].noteCurrentlyPlaying = note;
		}
	}
}

void CVEngine::setLossHandler(deluge::owners::Owner owner, LossHandler handler) {
	lossHandlers_[static_cast<int32_t>(owner)] = handler;
}

void CVEngine::claimOutputs(deluge::owners::Owner owner, uint8_t cvMask, uint8_t gateMask) {
	uint8_t systemGates = 0;
	for (uint8_t ch = 0; ch < NUM_GATE_CHANNELS; ch++) {
		if (gateChannels[ch].mode == GateType::SPECIAL) {
			systemGates |= 1 << ch; // run and clock gates belong to the system
		}
	}
	applyOwnership(ownership_.claim(owner, cvMask, gateMask, systemGates));
}

void CVEngine::releaseOutputs(uint8_t cvMask, uint8_t gateMask) {
	applyOwnership(ownership_.release(cvMask, gateMask));
}

/// Brings the note path in step with the new owners, then tells the owners that lost outputs
void CVEngine::applyOwnership(const deluge::owners::Change& change) {
	// Gates and CVs are compared against the previous state, so work out what changed before the cache is updated
	uint8_t prevCV = ownedCV_;
	uint8_t prevGate = ownedGate_;
	deluge::owners::Masks owned = ownership_.owned();
	ownedCV_ = owned.cv & ((1 << NUM_PHYSICAL_CV_CHANNELS) - 1);
	ownedGate_ = owned.gate & ((1 << NUM_GATE_CHANNELS) - 1);

	// Whoever writes first after a change must be heard, even if the code equals the last one written
	for (uint8_t ch = 0; ch < NUM_PHYSICAL_CV_CHANNELS; ch++) {
		lastOwnedCode_[ch] = -1;
		if (prevCV & ~ownedCV_ & (1 << ch)) {
			recalculateCVChannelVoltage(ch); // handed back to the notes
		}
	}
	// A gate that was handed back, taken from a generator, or taken from the notes while high, goes low first
	for (uint8_t ch = 0; ch < NUM_GATE_CHANNELS; ch++) {
		bool wasOwned = prevGate & (1 << ch);
		bool lost = false;
		for (int32_t o = 1; o < deluge::owners::kNumOwners; o++) {
			lost = lost || (change.lost[o].gate & (1 << ch));
		}
		bool newlyOwned = !wasOwned && (ownedGate_ & (1 << ch)) && gateChannels[ch].on; // a note's gate was still high
		if ((wasOwned && (!(ownedGate_ & (1 << ch)) || lost)) || newlyOwned) {
			switchGateOff(ch);
		}
	}

	for (int32_t o = 1; o < deluge::owners::kNumOwners; o++) {
		const deluge::owners::Masks& lost = change.lost[o];
		if (lost.any() && lossHandlers_[o] != nullptr) {
			lossHandlers_[o](lost.cv, lost.gate);
		}
	}
}

void CVEngine::sendOwnedGate(deluge::owners::Owner owner, uint8_t channel, bool high) {
	if (channel >= NUM_GATE_CHANNELS || ownership_.gateOwner(channel) != owner) {
		return;
	}
	if (gateChannels[channel].on == high) {
		return;
	}
	if (high) {
		// Not "instantly": the instant path leaves a gate-on that arrives soon after a gate-off waiting in
		// asapGateOutputPending, which only services gates 3 and 4, so gates 1 and 2 never went high
		switchGateOn(channel);
	}
	else {
		switchGateOff(channel);
	}
}

void CVEngine::sendOwnedVoltage(deluge::owners::Owner owner, uint8_t channel, uint16_t code) {
	if (channel >= NUM_PHYSICAL_CV_CHANNELS || ownership_.cvOwner(channel) != owner) {
		return;
	}
	if (lastOwnedCode_[channel] == code) {
		return;
	}
	lastOwnedCode_[channel] = code;
	sendVoltageOut(channel, quantiseCode(channel, code));
}

uint16_t CVEngine::quantiseCode(uint8_t channel, uint16_t code) const {
	if (!(quantisedCV_ & (1 << channel)) || currentSong == nullptr || cvChannels[channel].voltsPerOctave == 0) {
		return code;
	}
	const MusicalKey& key = currentSong->key;
	int32_t root = ((key.rootNote % 12) + 12) % 12;
	float perSemitone = 5.46f * cvChannels[channel].voltsPerOctave;
	int32_t snapped = deluge::quantiser::snapCode(code, perSemitone, root, key.modeNotes.toBits());
	return static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(snapped, 65535)));
}

void CVEngine::setQuantisedCV(uint8_t mask) {
	mask &= (1 << NUM_PHYSICAL_CV_CHANNELS) - 1;
	uint8_t changed = quantisedCV_ ^ mask;
	quantisedCV_ = mask;
	for (uint8_t ch = 0; ch < NUM_PHYSICAL_CV_CHANNELS; ch++) {
		if ((changed & (1 << ch)) && (ownedCV_ & (1 << ch)) && lastOwnedCode_[ch] >= 0) {
			sendVoltageOut(ch, quantiseCode(ch, static_cast<uint16_t>(lastOwnedCode_[ch])));
		}
	}
}

void CVEngine::setMutedGates(uint8_t mask) {
	mask &= (1 << NUM_GATE_CHANNELS) - 1;
	uint8_t changed = mutedGates_ ^ mask;
	mutedGates_ = mask;
	for (uint8_t ch = 0; ch < NUM_GATE_CHANNELS; ch++) {
		if (changed & (1 << ch)) {
			physicallySwitchGate(ch);
		}
	}
}

void CVEngine::setMutedCV(uint8_t mask) {
	mask &= (1 << NUM_PHYSICAL_CV_CHANNELS) - 1;
	uint8_t unmuted = mutedCV_ & ~mask;
	mutedCV_ = mask;
	for (uint8_t ch = 0; ch < NUM_PHYSICAL_CV_CHANNELS; ch++) {
		if (unmuted & (1 << ch)) {
			sendVoltageOut(ch, wantedVoltageCode_[ch]);
		}
	}
}

void CVEngine::setManualGates(uint8_t high, uint8_t taken) {
	high &= (1 << NUM_GATE_CHANNELS) - 1;
	taken &= (1 << NUM_GATE_CHANNELS) - 1;
	uint8_t changed = (manualGatesHigh_ ^ high) | (manualGatesTaken_ ^ taken);
	manualGatesHigh_ = high;
	manualGatesTaken_ = taken;
	for (uint8_t ch = 0; ch < NUM_GATE_CHANNELS; ch++) {
		if (changed & (1 << ch)) {
			physicallySwitchGate(ch);
		}
	}
}

void CVEngine::setManualCV(uint8_t cvMask) {
	cvMask &= (1 << NUM_PHYSICAL_CV_CHANNELS) - 1;
	uint8_t released = manualCV_ & ~cvMask;
	manualCV_ = cvMask;
	for (uint8_t ch = 0; ch < NUM_PHYSICAL_CV_CHANNELS; ch++) {
		if (released & (1 << ch)) {
			writeVoltage(ch, wantedVoltageCode_[ch]); // back to what the notes or generator want
		}
	}
}

void CVEngine::sendManualVoltage(uint8_t channel, uint16_t code) {
	if (channel < NUM_PHYSICAL_CV_CHANNELS && (manualCV_ & (1 << channel))) {
		writeVoltage(channel, code);
	}
}

void CVEngine::sendVoltageOut(uint8_t channel, uint16_t voltage) {
	if (channel < NUM_PHYSICAL_CV_CHANNELS) {
		wantedVoltageCode_[channel] = voltage;
		if (manualCV_ & (1 << channel)) {
			cvOutPending = false; // the manual layer is writing this channel; nothing to wait for
			return;
		}
	}
	writeVoltage(channel, voltage);
}

void CVEngine::writeVoltage(uint8_t channel, uint16_t voltage) {
	if (channel < NUM_PHYSICAL_CV_CHANNELS) {
		if (mutedCV_ & (1 << channel)) {
			// nothing will be written, so nothing is pending: gates waiting for "the CV write to finish" must go ahead
			cvOutPending = false;
			return;
		}
		lastVoltageCode_[channel] = voltage;
	}
	uint32_t output = (uint32_t)(0b00110000 | (1 << channel)) << 24;
	output |= (uint32_t)voltage << 8;
	// if we have a physical oled then we need to send via the pic
	if (deluge::hid::display::have_oled_screen) {
		enqueueCVMessage(channel, output);
	}
	else {
		R_RSPI_SendBasic32(SPI_CHANNEL_CV, output);
		cvOutPending = false;
	}
}

bool CVEngine::gateRecentlyOn(uint8_t channel, int32_t holdMs) const {
	if (channel >= NUM_GATE_CHANNELS) {
		return false;
	}
	if (mutedGates_ & (1 << channel)) {
		return false;
	}
	if (gateChannels[channel].on) {
		return true;
	}
	return gateEverOn_[channel] && (AudioEngine::audioSampleTimer - gateLastOnTime_[channel]) < (uint32_t)holdMs * 44;
}

void CVEngine::physicallySwitchGate(int32_t channel) {
	bool normal = gateChannels[channel].on && !(manualGatesTaken_ & (1 << channel));
	bool high = (normal || (manualGatesHigh_ & (1 << channel))) && !(mutedGates_ & (1 << channel));
	if (high && !gateWasHigh_[channel]) {
		gateRises_[channel]++;
	}
	gateWasHigh_[channel] = high;
	if (high) {
		gateLastOnTime_[channel] = AudioEngine::audioSampleTimer;
		gateEverOn_[channel] = true;
	}
	// setOutputState is inverted - sending true turns the gate off
	int32_t on = high == (gateChannels[channel].mode == GateType::S_TRIG);
	setOutputState(gatePort[channel], gatePin[channel], on);
}

void CVEngine::setCVVoltsPerOctave(uint8_t channel, uint8_t value) {
	cvChannels[channel].voltsPerOctave = value;
	recalculateCVChannelVoltage(channel);
}

void CVEngine::setCVTranspose(uint8_t channel, int32_t semitones, int32_t cents) {
	cvChannels[channel].transpose = semitones;
	cvChannels[channel].cents = cents;
	recalculateCVChannelVoltage(channel);
}

void CVEngine::setCVPitchBend(uint8_t channel, int32_t value, bool outputToo) {
	cvChannels[channel].pitchBend = value;
	if (outputToo) {
		recalculateCVChannelVoltage(channel);
	}
}

// Does it even if the corresponding gate isn't "on", because the note might still be audible on the connected physical
// synth
void CVEngine::recalculateCVChannelVoltage(uint8_t channel) {
	if (ownedCV_ & (1 << channel)) {
		return;
	}
	int32_t voltage = calculateVoltage(cvChannels[channel].noteCurrentlyPlaying, channel);

	voltage = std::min(voltage, (int32_t)65535);
	voltage = std::max(voltage, (int32_t)0);
	sendVoltageOut(channel, voltage);
}

// Represents 1V as 6552. So 10V is 65520.
int32_t CVEngine::calculateVoltage(int32_t note, uint8_t channel) {
	double transposedNoteCode = (double)(note + cvChannels[channel].transpose)
	                            + (double)cvChannels[channel].cents * 0.01
	                            + (double)cvChannels[channel].pitchBend / (1 << 23);

	int32_t voltage;
	// Hz per volt
	if (cvChannels[channel].voltsPerOctave == 0) {
		voltage = round(pow((double)2, (transposedNoteCode - 60) / 12)
		                * 6552); // Puts middle C at 1V - I think? Would 2V be better?
	}

	// Volts per octave
	else {
		voltage =
		    (transposedNoteCode - 24) * 5.46 * cvChannels[channel].voltsPerOctave
		    + 0.5; // The 0.5 rounds it. And it's 5.46 rather than 546 because voltsPerOctave is in 0.01's of a volt.
	}

	return voltage;
}

void CVEngine::analogOutTick() {
	// we need to do this in case there's a clock pending, otherwise both will be sent at once.
	// gate update function checks and sends the update if there is
	updateGateOutputs();
	clockState = !clockState;
	updateClockOutput();
}

void CVEngine::playbackBegun() {
	deluge::chaos::runner::playbackBegun();
	deluge::turing::runner::playbackBegun();
	deluge::voice::runner::playbackBegun();
	deluge::marbles::runner::playbackBegun();
	deluge::rungler::runner::playbackBegun();
	deluge::neurons::runner::playbackBegun();
	deluge::kuramoto::runner::playbackBegun();
	deluge::billiards::runner::playbackBegun();
	deluge::sandpile::runner::playbackBegun();
	deluge::euclid::evolver::playbackBegun();
	clockState = false;
	updateRunOutput();
}

void CVEngine::playbackEnded() {
	clockState = false;
	updateClockOutput();
	updateRunOutput();
}

void CVEngine::setGateType(uint8_t channel, GateType value) {
	GateType oldValue = gateChannels[channel].mode;

	gateChannels[channel].mode = value;

	// We now need to update the output's physical status

	// If it's been set to a "special" type...
	if (value == GateType::SPECIAL) {

		// Clock
		if (channel == WHICH_GATE_OUTPUT_IS_CLOCK) {
			if (playbackHandler.isInternalClockActive()) {
				playbackHandler.resyncAnalogOutTicksToInternalTicks();
			}
			updateClockOutput();
		}

		// Run
		else if (channel == WHICH_GATE_OUTPUT_IS_RUN) {
			updateRunOutput();
		}
	}

	else {
		physicallySwitchGate(channel);

		if (oldValue == GateType::SPECIAL) {
			// If we just stopped clock output...
			if (channel == WHICH_GATE_OUTPUT_IS_CLOCK) {
				playbackHandler.triggerClockOutTickScheduled = false;
			}
		}
	}
}

void CVEngine::updateClockOutput() {
	if (clockOutputPending) {
		D_PRINTLN("update clock while clock pending");
	}
	if (gateChannels[WHICH_GATE_OUTPUT_IS_CLOCK].mode != GateType::SPECIAL) {
		return;
	}

	gateChannels[WHICH_GATE_OUTPUT_IS_CLOCK].on = clockState;
	clockOutputPending = true;
}

void CVEngine::updateRunOutput() {
	if (gateChannels[WHICH_GATE_OUTPUT_IS_RUN].mode != GateType::SPECIAL) {
		return;
	}

	bool runState = (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn);

	if (runState) {
		switchGateOn(WHICH_GATE_OUTPUT_IS_RUN,
		             true); // Try to do instantly, because it's actually good if RUN can switch on before the first
		                    // clock is sent
	}
	else {
		switchGateOff(WHICH_GATE_OUTPUT_IS_RUN);
	}
}

bool CVEngine::isTriggerClockOutputEnabled() {
	return (gateChannels[WHICH_GATE_OUTPUT_IS_CLOCK].mode == GateType::SPECIAL);
}
void CVEngine::cvOutUpdated() {
	cvOutPending = false;
	updateGateOutputs();
}

extern "C" {
void cvSent() {
	cvEngine.cvOutUpdated();
}
}