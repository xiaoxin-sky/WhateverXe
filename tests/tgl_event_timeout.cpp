#include "../WhateverXe/kern_tgl_event_timeout.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace TGLEventTimeout;

int main() {
	uint8_t engine = 0xFF;
	assert(engineForStamp(0, 1, engine) && engine == 0);
	assert(engineForStamp(0, 12, engine) && engine == 0);
	assert(engineForStamp(0, 24, engine) && engine == 1);
	assert(engineForStamp(0x8000ULL, 1, engine) && engine == 1);
	assert(!engineForStamp(0, -1, engine) && !engineForStamp(0, 60, engine));

	assert(isDisplayStamp(50, 48, 55));
	assert(!isDisplayStamp(1, 48, 55));

	assert(!shouldProbeFallback(0x20, 1, 48, 55, 3000, 2000));
	assert(!shouldProbeFallback(0, 50, 48, 55, 3000, 2000));
	assert(!shouldProbeFallback(0, 1, 48, 55, 1999, 2000));
	assert(shouldProbeFallback(0, 1, 48, 55, 2000, 2000));

	State s {};
	assert(noteNull(s, 0, 1000, 500) == 1);
	assert(noteNull(s, 0, 1400, 500) == 2);
	assert(noteNull(s, 0, 2000, 500) == 1); // expired window resets streak
	noteNonNull(s, 0);
	assert(s.consecutiveNulls[0] == 0 && s.nativeNonNull == 1 && s.nativeNull == 3);

	int dummyCtx = 1, dummyChan = 2;
	assert(!canFallbackRepeated(1, &dummyCtx, &dummyChan));
	assert(canFallbackRepeated(2, &dummyCtx, &dummyChan));
	assert(!canFallbackRepeated(2, &dummyCtx, nullptr));

	assert(canFallbackBCS(rcsEngine, nullptr, nullptr, &dummyCtx, &dummyChan));
	assert(!canFallbackBCS(bcsEngine, nullptr, nullptr, &dummyCtx, &dummyChan));
	assert(!canFallbackBCS(rcsEngine, &dummyCtx, nullptr, &dummyCtx, &dummyChan));
	assert(!canFallbackBCS(rcsEngine, nullptr, nullptr, &dummyCtx, nullptr));

	std::vector<uint8_t> image(lutOffset + TGLSameEngineWait::tableSize, 0xCC);
	memcpy(image.data() + eventTimeoutOffset, eventTimeoutHead, sizeof(eventTimeoutHead));
	memcpy(image.data() + fiveSecImmOffset, fiveSecImm, sizeof(fiveSecImm));
	memcpy(image.data() + haltOffset, haltHead, sizeof(haltHead));
	memcpy(image.data() + resumeOffset, resumeHead, sizeof(resumeHead));
	memcpy(image.data() + getActiveOffset, getActiveHead, sizeof(getActiveHead));
	memcpy(image.data() + prepareResetOffset, prepareResetHead, sizeof(prepareResetHead));
	memcpy(image.data() + cs5GetActiveSlotOffset, cs5GetActiveSlotBytes, sizeof(cs5GetActiveSlotBytes));
	memcpy(image.data() + resetFlip1c3cOffset, resetFlip1c3cBytes, sizeof(resetFlip1c3cBytes));
	memcpy(image.data() + submitReadOtherSlotOffset, submitReadOtherSlotBytes, sizeof(submitReadOtherSlotBytes));
	memcpy(image.data() + moveWaitEntryOffset, moveWaitEntryBytes, sizeof(moveWaitEntryBytes));
	memcpy(image.data() + moveWaitRevOffset, moveWaitRevBytes, sizeof(moveWaitRevBytes));
	memcpy(image.data() + moveWaitMaskOffset, moveWaitMaskBytes, sizeof(moveWaitMaskBytes));
	memcpy(image.data() + evalWaitClearOffset, evalWaitClearBytes, sizeof(evalWaitClearBytes));
	memcpy(image.data() + lutOffset, TGLSameEngineWait::table, TGLSameEngineWait::tableSize);
	memcpy(image.data() + lutSciOffset, TGLSameEngineWait::sciTable, TGLSameEngineWait::tableSize);
	assert(qualified(image.data()));
	for (auto [at, size] : {
			std::pair<uint32_t, size_t>{eventTimeoutOffset, sizeof(eventTimeoutHead)},
			{fiveSecImmOffset, sizeof(fiveSecImm)},
			{haltOffset, sizeof(haltHead)},
			{resumeOffset, sizeof(resumeHead)},
			{getActiveOffset, sizeof(getActiveHead)},
			{prepareResetOffset, sizeof(prepareResetHead)},
			{cs5GetActiveSlotOffset, sizeof(cs5GetActiveSlotBytes)},
			{resetFlip1c3cOffset, sizeof(resetFlip1c3cBytes)},
			{submitReadOtherSlotOffset, sizeof(submitReadOtherSlotBytes)},
			{moveWaitEntryOffset, sizeof(moveWaitEntryBytes)},
			{moveWaitRevOffset, sizeof(moveWaitRevBytes)},
			{moveWaitMaskOffset, sizeof(moveWaitMaskBytes)},
			{evalWaitClearOffset, sizeof(evalWaitClearBytes)},
			{lutOffset, TGLSameEngineWait::tableSize},
			{lutSciOffset, TGLSameEngineWait::tableSize}})
		for (size_t i = 0; i < size; ++i) {
			image[at + i] ^= 1;
			assert(!qualified(image.data()));
			image[at + i] ^= 1;
		}
	assert(qualified(image.data()));

	// rescueStreamer: alternate ExecList slot and software WaitQueue promotion.
	alignas(16) uint8_t cs[0x1C80] {}, item0[0x40] {}, item1[0x40] {}, ctx[0x100] {}, chan[0x40] {};
	*reinterpret_cast<void **>(item0) = ctx;
	*reinterpret_cast<void **>(ctx + 0xB8) = chan;
	Action act = Action::None;
	DeadWait dw {};

	// Invalid activeSlot (>1) refuses rescue.
	uint32_t badSlot = 2;
	memcpy(cs + csActiveSlotOffset, &badSlot, 4);
	assert(rescueStreamer(cs, 1, act, &dw) == nullptr && act == Action::None && !dw.valid);

	// Alternate ExecList slot promotion sets fCanSubmit (0x1C3C) = 1.
	memset(cs, 0, sizeof(cs));
	void *pItem0 = item0;
	memcpy(cs + csExecListOffset + 16, &pItem0, sizeof(pItem0)); // slot 1 non-empty while activeSlot == 0
	assert(rescueStreamer(cs, 1, act, &dw) == chan && act == Action::FallbackAltSlot && !dw.valid);
	uint32_t slotAfter = 0;
	memcpy(&slotAfter, cs + csActiveSlotOffset, 4);
	assert(slotAfter == 1 && cs[csCanSubmitOffset] == 1);

	// Software WaitQueue promotion (semaphore wait on stamp 24, val 0x159 by stamp 1) sets fCanSubmit = 1 and reports DeadWait.
	memset(cs, 0, sizeof(cs));
	uint32_t itemAge = 7, itemFlags = 0x20;
	memcpy(item0 + 0x0C, &itemAge, 4);
	memcpy(item0 + 0x1C, &itemFlags, 4);
	uint64_t waitMask = 1ULL << 1;
	uint64_t revMask = (1ULL << 1) | (1ULL << 6);
	memcpy(cs + csWaitMaskOffset, &waitMask, 8);
	memcpy(cs + csWaitRevOffset + 24 * 64, &revMask, 8);
	auto *entry = cs + csWaitEntriesOffset + 1 * 32;
	void *pItem1 = item1;
	uint32_t waitWord = 0x00010018U; // waitStampIdx=24, flag bit 0 (0x10000)
	uint32_t waitVal = 0x159U;
	memcpy(entry + 0x00, &pItem0, sizeof(pItem0));
	memcpy(entry + 0x08, &waitWord, 4);
	memcpy(entry + 0x0C, &waitVal, 4);
	memcpy(entry + 0x10, &pItem1, sizeof(pItem1));
	assert(rescueStreamer(cs, 1, act, &dw) == chan && act == Action::FallbackWaitQueue);
	assert(dw.valid && dw.stampIdx == 24 && dw.stampVal == 0x159U);
	assert(cs[csCanSubmitOffset] == 1);
	void *exec0 = nullptr, *exec1 = nullptr;
	memcpy(&exec0, cs + csExecListOffset, sizeof(exec0));
	memcpy(&exec1, cs + csExecListOffset + 8, sizeof(exec1));
	assert(exec0 == item0 && exec1 == item1);
	memcpy(&waitMask, cs + csWaitMaskOffset, 8);
	memcpy(&revMask, cs + csWaitRevOffset + 24 * 64, 8);
	assert(waitMask == 0 && revMask == (1ULL << 6));
	memcpy(&itemAge, item0 + 0x0C, 4);
	memcpy(&itemFlags, item0 + 0x1C, 4);
	assert(itemAge == 0 && (itemFlags & 0x30U) == 0x10U);
	void *entryAfter = nullptr;
	uint32_t entryWordAfter = 0, entryValAfter = 0;
	memcpy(&entryAfter, entry + 0x00, sizeof(entryAfter));
	memcpy(&entryWordAfter, entry + 0x08, 4);
	memcpy(&entryValAfter, entry + 0x0C, 4);
	assert(entryAfter == nullptr && (entryWordAfter & 0x3FFFFU) == 0xFFFFU && entryValAfter == 0xFFFFFFFFU);
	puts("event timeout: engine LUT, display guard, streak window, BCS/repeated/AltSlot/WaitQueue rescue, exact bytes");
}
