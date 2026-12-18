// Fallback channel selection when IGAccelEventMachine::eventTimeout returns
// nullptr on a stalled TGL host-scheduler engine (donor BA3AA1C0).
//
// In multi-channel host scheduling, IOAccelEventMachine2::restart_channel calls
// IGAccelEventMachine::eventTimeout(stamp_idx). When it returns nullptr, IOAccel
// logs GPURestartSkipped ("no channel associated with stamp_idx") and eventually
// GPURestartDeferred, leaving the GPU permanently hung (or triggering a 40 s
// WindowServer watchdog crash). Three native exits cause this after
// checkForProgress(~3.2 s) fails:
//   - Reason 4: the reported engine (e.g. RCS 0) is idle because a cross-engine
//     dependency on BCS (engine 1) is the actual hung ring.
//   - Reason 5: an active context on the reported engine has a different
//     stampIndex and elapsedNs < 5 s, so repeated timeouts keep skipping reset.
//   - WaitQueue / AltSlot deadlock: MI_SEMAPHORE_WAIT triggers ACTIVE_TO_IDLE
//     (WAIT_ON_SEMAPHORE) and moveItemToWaitQueue moves the stalled context out
//     of fExecList[fActiveSlot][0] into the software WaitQueue (cs+0x3C0 /
//     cs+0x1400). Both getActiveContexts() and processGPUReset() only inspect
//     fExecList[fActiveSlot][0], so native recovery skips reset indefinitely.
//
// This helper runs only after the native eventTimeout returns nullptr and spent
// >= minProgressWaitNs (ruling out display stamps, disabled recovery, or early
// progress). It preserves the native pause -> halt -> getActiveContexts ->
// prepareGPUReset contract and never alters non-null native returns.
#ifndef kern_tgl_event_timeout_hpp
#define kern_tgl_event_timeout_hpp
#include "kern_tgl_same_engine_wait.hpp"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace TGLEventTimeout {
constexpr uint32_t eventTimeoutOffset = 0x15F22;   // IGAccelEventMachine::eventTimeout(int)
constexpr uint32_t fiveSecImmOffset = 0x160C1;     // movabsq $0x12a05f200, %rax
constexpr uint32_t haltOffset = 0x56978;           // IGScheduler::haltCommandStreamer(IGHwCsType)
constexpr uint32_t resumeOffset = 0x56A2E;         // IGScheduler::resumeCommandStreamer(IGHwCsType)
constexpr uint32_t getActiveOffset = 0x380EC;      // IGScheduler5::getActiveContexts(...)
constexpr uint32_t prepareResetOffset = 0x390D8;   // IGScheduler5::prepareGPUReset(IGHwCsType)
constexpr uint32_t cs5GetActiveSlotOffset = 0x3A32A; // cs->fActiveSlot (+0x50) and fExecList (+0x30)
constexpr uint32_t resetFlip1c3cOffset = 0x3A507;    // processGPUReset: cmpb $0, 0x1c3c(%r14) -> flip fActiveSlot
constexpr uint32_t submitReadOtherSlotOffset = 0x3A695; // submitExecList: reads fExecList[1 - fActiveSlot][0]
constexpr uint32_t moveWaitEntryOffset = 0x3C4AE;    // moveItemToWaitQueue: cs+0x1400
constexpr uint32_t moveWaitRevOffset = 0x3C514;      // moveItemToWaitQueue: cs+0x400
constexpr uint32_t moveWaitMaskOffset = 0x3C5C1;     // moveItemToWaitQueue: cs+0x3C0
constexpr uint32_t evalWaitClearOffset = 0x3B925;    // evalWaitQueue: clear cs+0x3C0
constexpr uint32_t lutSciOffset = 0xA0280;           // IG_STAMP_INDEX_TO_HWCS_LUT_SCI (in eventTimeout)
constexpr uint32_t lutOffset = 0xA0290;              // IG_STAMP_INDEX_TO_HWCS_LUT (in eventTimeout)

constexpr uint32_t schedStreamerTableOffset = 0xCA0; // IGScheduler5::fCommandStreamers[engine]
constexpr uint32_t csExecListOffset = 0x30;          // IGHardwareCommandStreamer5::fExecList[2][2]
constexpr uint32_t csActiveSlotOffset = 0x50;        // IGHardwareCommandStreamer5::fActiveSlot
constexpr uint32_t csWaitMaskOffset = 0x3C0;         // IGHardwareCommandStreamer5::fWaitMask
constexpr uint32_t csWaitRevOffset = 0x400;          // reverse wake bitmaps [64] (stride 64)
constexpr uint32_t csWaitEntriesOffset = 0x1400;     // WaitQueueEntry[64] (stride 32)
constexpr uint32_t csCanSubmitOffset = 0x1C3C;       // IGHardwareCommandStreamer5::fCanSubmit (1 -> processGPUReset flips slot)

constexpr uint64_t minProgressWaitNs = 2ULL * 1000 * 1000 * 1000; // 2 s: rules out early return
constexpr uint64_t repeatWindowNs = 15ULL * 1000 * 1000 * 1000;   // 15 s: consecutive null window
constexpr uint32_t repeatThreshold = 2;                           // 2 consecutive nulls (> ~6.4 s)
constexpr uint8_t rcsEngine = 0;
constexpr uint8_t bcsEngine = 1;
constexpr uint8_t maxTrackedEngines = 8;

// 23-byte prologue of IGAccelEventMachine::eventTimeout(int): no RIP-relative.
constexpr uint8_t eventTimeoutHead[] {
	0x55,0x48,0x89,0xE5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,
	0x48,0x83,0xEC,0x18,0x41,0x89,0xF5,0x49,0x89,0xFE};
constexpr uint8_t fiveSecImm[] {0x48,0xB8,0x00,0xF2,0x05,0x2A,0x01,0x00,0x00,0x00};
constexpr uint8_t haltHead[] {
	0x55,0x48,0x89,0xE5,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x41,0x89,0xF6,0x49,0x89};
constexpr uint8_t resumeHead[] {
	0x55,0x48,0x89,0xE5,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x41,0x89,0xF6,0x49,0x89};
constexpr uint8_t getActiveHead[] {
	0x55,0x48,0x89,0xE5,0x89,0xF0,0x48,0x8B,0xBC,0xC7,0xA0,0x0C,0x00,0x00,0x48,0x89};
constexpr uint8_t prepareResetHead[] {
	0x55,0x48,0x89,0xE5,0x5D,0xC3};
constexpr uint8_t cs5GetActiveSlotBytes[] {
	0x8B,0x47,0x50,0x48,0xC1,0xE0,0x04,0x48,0x8B,0x44,0x07,0x30};
constexpr uint8_t resetFlip1c3cBytes[] {
	0x41,0x80,0xBE,0x3C,0x1C,0x00,0x00,0x00,0x74,0x0D,0xB8,0x01,0x00,0x00,0x00,0x41,0x2B,0x46,0x50,0x41};
constexpr uint8_t submitReadOtherSlotBytes[] {
	0xB8,0x01,0x00,0x00,0x00,0x2B,0x47,0x50,0x48,0xC1,0xE0,0x04,0x48,0x8B,0x4C,0x07,0x30};
constexpr uint8_t moveWaitEntryBytes[] {0x4D,0x89,0xAC,0x1E,0x00,0x14,0x00,0x00};
constexpr uint8_t moveWaitRevBytes[] {0x48,0x09,0xB4,0xD0,0x00,0x04,0x00,0x00};
constexpr uint8_t moveWaitMaskBytes[] {0x49,0x09,0x94,0xC7,0xC0,0x03,0x00,0x00};
constexpr uint8_t evalWaitClearBytes[] {0x4E,0x21,0xBC,0xEB,0xC0,0x03,0x00,0x00};

inline bool qualified(const uint8_t *image) {
	return !memcmp(image + eventTimeoutOffset, eventTimeoutHead, sizeof(eventTimeoutHead)) &&
		!memcmp(image + fiveSecImmOffset, fiveSecImm, sizeof(fiveSecImm)) &&
		!memcmp(image + haltOffset, haltHead, sizeof(haltHead)) &&
		!memcmp(image + resumeOffset, resumeHead, sizeof(resumeHead)) &&
		!memcmp(image + getActiveOffset, getActiveHead, sizeof(getActiveHead)) &&
		!memcmp(image + prepareResetOffset, prepareResetHead, sizeof(prepareResetHead)) &&
		!memcmp(image + cs5GetActiveSlotOffset, cs5GetActiveSlotBytes, sizeof(cs5GetActiveSlotBytes)) &&
		!memcmp(image + resetFlip1c3cOffset, resetFlip1c3cBytes, sizeof(resetFlip1c3cBytes)) &&
		!memcmp(image + submitReadOtherSlotOffset, submitReadOtherSlotBytes, sizeof(submitReadOtherSlotBytes)) &&
		!memcmp(image + moveWaitEntryOffset, moveWaitEntryBytes, sizeof(moveWaitEntryBytes)) &&
		!memcmp(image + moveWaitRevOffset, moveWaitRevBytes, sizeof(moveWaitRevBytes)) &&
		!memcmp(image + moveWaitMaskOffset, moveWaitMaskBytes, sizeof(moveWaitMaskBytes)) &&
		!memcmp(image + evalWaitClearOffset, evalWaitClearBytes, sizeof(evalWaitClearBytes)) &&
		!memcmp(image + lutOffset, TGLSameEngineWait::table, TGLSameEngineWait::tableSize) &&
		!memcmp(image + lutSciOffset, TGLSameEngineWait::sciTable, TGLSameEngineWait::tableSize);
}

inline bool engineForStamp(uint64_t flags, int32_t stampIdx, uint8_t &engineOut) {
	if (stampIdx < 0 || static_cast<uint32_t>(stampIdx) > TGLSameEngineWait::lastIndex) return false;
	const uint8_t *selected = (flags & TGLSameEngineWait::singleChannelMask) ?
		TGLSameEngineWait::sciTable : TGLSameEngineWait::table;
	engineOut = selected[stampIdx];
	return engineOut < maxTrackedEngines;
}

inline bool isDisplayStamp(int32_t stampIdx, int32_t minStamp, int32_t maxStamp) {
	return stampIdx >= minStamp && stampIdx <= maxStamp;
}

enum class Action : uint32_t {
	None = 0,
	FallbackBCS = 1,       // Reason 4: RCS idle while BCS holds an active context
	FallbackRepeated = 2,  // Reason 5: repeated native nulls on the same engine
	FallbackAltSlot = 3,   // Active ExecList slot empty while alternate slot holds an item
	FallbackWaitQueue = 4, // Stalled item rescued from software WaitQueue into fExecList
};

struct State {
	uint64_t calls {};
	uint64_t nativeNonNull {};
	uint64_t nativeNull {};
	uint64_t fallbackBCS {};
	uint64_t fallbackRepeated {};
	uint64_t fallbackWaitQueue {};
	uint64_t lastDurationNs {};
	uint64_t lastElapsedNs {};
	uint64_t lastRcsWaitMask {};
	uint64_t lastBcsWaitMask {};
	uint32_t lastStampIdx {};
	uint32_t lastEngine {};
	uint32_t lastAction {};
	uint32_t lastChannelStamp {};
	uint32_t consecutiveNulls[maxTrackedEngines] {};
	uint64_t lastNullAt[maxTrackedEngines] {};
};

inline void noteNonNull(State &s, uint8_t engine) {
	++s.nativeNonNull;
	if (engine < maxTrackedEngines) {
		s.consecutiveNulls[engine] = 0;
		s.lastNullAt[engine] = 0;
	}
}

inline uint32_t noteNull(State &s, uint8_t engine, uint64_t now, uint64_t repeatWindow) {
	++s.nativeNull;
	if (engine >= maxTrackedEngines) return 0;
	const bool within = s.lastNullAt[engine] && now >= s.lastNullAt[engine] &&
		(now - s.lastNullAt[engine]) <= repeatWindow;
	s.consecutiveNulls[engine] = within ? (s.consecutiveNulls[engine] + 1) : 1;
	s.lastNullAt[engine] = now;
	return s.consecutiveNulls[engine];
}

inline bool shouldProbeFallback(uint64_t flags, int32_t stampIdx, int32_t displayMin,
		int32_t displayMax, uint64_t duration, uint64_t minWait) {
	if (flags & 0x20ULL) return false; // hang recovery disabled on accelerator
	if (isDisplayStamp(stampIdx, displayMin, displayMax)) return false;
	return duration >= minWait;
}

inline bool canFallbackRepeated(uint32_t streak, void *ctx0, void *channel) {
	return streak >= repeatThreshold && ctx0 != nullptr && channel != nullptr;
}

inline bool canFallbackBCS(uint8_t engine, void *rcsCtx0, void *rcsCtx1, void *bcsCtx0, void *bcsChannel) {
	return engine == rcsEngine && rcsCtx0 == nullptr && rcsCtx1 == nullptr &&
		bcsCtx0 != nullptr && bcsChannel != nullptr;
}

inline void *streamerForEngine(void *scheduler, uint8_t engine) {
	if (!scheduler || engine >= maxTrackedEngines) return nullptr;
	void *cs = nullptr;
	memcpy(&cs, static_cast<uint8_t *>(scheduler) + schedStreamerTableOffset + static_cast<size_t>(engine) * 8, sizeof(cs));
	return cs;
}

inline uint64_t readWaitMask(void *cs) {
	if (!cs) return 0;
	uint64_t mask = 0;
	memcpy(&mask, static_cast<uint8_t *>(cs) + csWaitMaskOffset, sizeof(mask));
	return mask;
}

struct DeadWait {
	bool valid {};
	uint32_t stampIdx {};
	uint32_t stampVal {};
};

// Called only while scheduler is paused, streamer is halted, and
// fExecList[fActiveSlot][0] is nullptr. Promotes either the alternate ExecList
// slot or a stalled WaitQueue entry (matching evalWaitQueue's pop/cleanup at
// 0x3b864..0x3b971) into fExecList[fActiveSlot] and sets cs+0x1C3C = 1 so
// processGPUReset() (0x3a507) flips fActiveSlot and submitExecList(0x80)
// (0x3a695) always reads the promoted non-null item instead of NULL.
inline void *rescueStreamer(void *cs, int32_t preferredStamp, Action &actionOut, DeadWait *deadWaitOut = nullptr) {
	actionOut = Action::None;
	if (deadWaitOut) *deadWaitOut = {};
	if (!cs) return nullptr;
	auto *csBytes = static_cast<uint8_t *>(cs);
	uint32_t activeSlot = 0;
	memcpy(&activeSlot, csBytes + csActiveSlotOffset, sizeof(activeSlot));
	if (activeSlot > 1) return nullptr;

	// 1. Check the alternate ExecList slot first.
	const uint32_t otherSlot = 1U - activeSlot;
	void *otherItem = nullptr;
	memcpy(&otherItem, csBytes + csExecListOffset + static_cast<size_t>(otherSlot) * 16, sizeof(otherItem));
	if (otherItem) {
		void *ctx = *reinterpret_cast<void **>(otherItem);
		void *channel = ctx ? *reinterpret_cast<void **>(static_cast<uint8_t *>(ctx) + 0xB8) : nullptr;
		if (channel) {
			memcpy(csBytes + csActiveSlotOffset, &otherSlot, sizeof(otherSlot));
			csBytes[csCanSubmitOffset] = 1;
			actionOut = Action::FallbackAltSlot;
			return channel;
		}
	}

	// 2. Check the software WaitQueue (cs+0x3C0 / cs+0x1400).
	uint64_t waitMask = 0;
	memcpy(&waitMask, csBytes + csWaitMaskOffset, sizeof(waitMask));
	if (!waitMask) return nullptr;
	int32_t targetIdx = -1;
	if (preferredStamp >= 0 && preferredStamp < 64 && (waitMask & (1ULL << preferredStamp))) {
		targetIdx = preferredStamp;
	} else {
		targetIdx = __builtin_ctzll(waitMask);
	}
	if (targetIdx < 0 || targetIdx >= 64) return nullptr;

	auto *entry = csBytes + csWaitEntriesOffset + static_cast<size_t>(targetIdx) * 32;
	void *item0 = nullptr;
	void *item1 = nullptr;
	memcpy(&item0, entry + 0x00, sizeof(item0));
	memcpy(&item1, entry + 0x10, sizeof(item1));
	if (!item0) return nullptr;
	void *ctx = *reinterpret_cast<void **>(item0);
	void *channel = ctx ? *reinterpret_cast<void **>(static_cast<uint8_t *>(ctx) + 0xB8) : nullptr;
	if (!channel) return nullptr;

	// Match evalWaitQueue (0x3b864..0x3b971) cleanup before moving to fExecList.
	const uint32_t zero = 0;
	memcpy(static_cast<uint8_t *>(item0) + 0x0C, &zero, sizeof(zero));
	uint32_t waitWord0 = 0;
	memcpy(&waitWord0, entry + 0x08, sizeof(waitWord0));
	if (waitWord0 & 0x10000U) {
		uint32_t itemFlags = 0;
		memcpy(&itemFlags, static_cast<uint8_t *>(item0) + 0x1C, sizeof(itemFlags));
		const uint32_t nextState = (itemFlags + 0x30U) & 0x30U;
		itemFlags = (itemFlags & ~0x30U) | nextState;
		memcpy(static_cast<uint8_t *>(item0) + 0x1C, &itemFlags, sizeof(itemFlags));
		const uint16_t waitStampIdx = static_cast<uint16_t>(waitWord0 & 0xFFFFU);
		if (deadWaitOut && waitStampIdx <= TGLSameEngineWait::lastIndex) {
			uint32_t waitStampVal = 0;
			memcpy(&waitStampVal, entry + 0x0C, sizeof(waitStampVal));
			deadWaitOut->valid = true;
			deadWaitOut->stampIdx = waitStampIdx;
			deadWaitOut->stampVal = waitStampVal;
		}
		if (waitStampIdx < 64) {
			auto *revPtr = csBytes + csWaitRevOffset + static_cast<size_t>(waitStampIdx) * 64;
			uint64_t revMask = 0;
			memcpy(&revMask, revPtr, sizeof(revMask));
			revMask &= ~(1ULL << targetIdx);
			memcpy(revPtr, &revMask, sizeof(revMask));
		}
	}

	memcpy(csBytes + csExecListOffset + static_cast<size_t>(activeSlot) * 16, &item0, sizeof(item0));
	memcpy(csBytes + csExecListOffset + static_cast<size_t>(activeSlot) * 16 + 8, &item1, sizeof(item1));
	csBytes[csCanSubmitOffset] = 1;
	waitMask &= ~(1ULL << targetIdx);
	memcpy(csBytes + csWaitMaskOffset, &waitMask, sizeof(waitMask));

	void *nullPtr = nullptr;
	const uint32_t invalidStamp = 0xFFFFFFFFU;
	const uint32_t clearedWord0 = (waitWord0 & 0xFFFC0000U) | 0xFFFFU;
	uint32_t waitWord1 = 0;
	memcpy(&waitWord1, entry + 0x18, sizeof(waitWord1));
	const uint32_t clearedWord1 = (waitWord1 & 0xFFFC0000U) | 0xFFFFU;
	memcpy(entry + 0x00, &nullPtr, sizeof(nullPtr));
	memcpy(entry + 0x08, &clearedWord0, sizeof(clearedWord0));
	memcpy(entry + 0x0C, &invalidStamp, sizeof(invalidStamp));
	memcpy(entry + 0x10, &nullPtr, sizeof(nullPtr));
	memcpy(entry + 0x18, &clearedWord1, sizeof(clearedWord1));
	memcpy(entry + 0x1C, &invalidStamp, sizeof(invalidStamp));

	actionOut = Action::FallbackWaitQueue;
	return channel;
}
}
#endif
