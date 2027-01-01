#include "common/processorRoom.h"

#include <cstdio>

using Common::ProcessorRoom;

namespace {

int g_failures = 0;

void Check(bool condition, const char* what) {
	if (!condition) {
		std::printf("FAILED: %s\n", what);
		++g_failures;
	}
}

}

int main() {
	ProcessorRoom room;
	for (uint32_t note = 1; note < ProcessorRoom::CalmNotes; ++note) {
		Check(!room.Note(6.0, 0.2), "not before it was calm for a while");
	}
	Check(room.Note(6.0, 0.2), "calm long enough");
	Check(room.Note(ProcessorRoom::FewestFree, ProcessorRoom::MostOthers), "the limits themselves are fine");
	for (int note = 0; note < 20; ++note) room.Note(6.0, 0.5);
	Check(room.Note(6.0, 2.0), "a moment of load does not matter");
	bool spare = true;
	for (int note = 0; note < 8; ++note) spare = room.Note(6.0, 2.0);
	Check(!spare, "another program needs processors");
	for (uint32_t note = 1; note < ProcessorRoom::CalmNotes; ++note) {
		Check(!room.Note(6.0, 0.2), "comes back only after a while");
	}
	Check(!room.Note(0.5, 0.0), "the title itself needs them all: counting starts over");
	for (uint32_t note = 1; note < ProcessorRoom::CalmNotes; ++note) {
		Check(!room.Note(6.0, 0.2), "counting started over");
	}
	Check(room.Note(6.0, 0.2), "calm again");
	if (g_failures == 0) std::puts("kyty_shim_processor_room: ok");
	return g_failures == 0 ? 0 : 1;
}
