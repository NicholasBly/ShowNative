#include "graphics/host_gpu/renderer/jobRuns.h"

#include <algorithm>
#include <array>

namespace Libs::Graphics {

namespace {

constexpr uint32_t StartWords = 24;

struct Program {
	uint32_t constants_index; // of the job's constants in its resources, which end with them
	uint64_t start;           // checksum of its first words, which tell it from every other program seen
};

// Both add up with atomic operations only, so the jobs of a run may work at the same time.
constexpr std::array<Program, 2> Programs {{{8u, 0x0d7c0a1d8a946f19ull}, {4u, 0x6c535bebaa2f1967ull}}};

// FNV-1a over whole words.
uint64_t StartSum(uint64_t address) {
	const auto* const words = reinterpret_cast<const uint32_t*>(address);
	uint64_t          sum   = 0xcbf29ce484222325ull;
	for (uint32_t i = 0; i < StartWords; i++) sum = (sum ^ words[i]) * 0x100000001b3ull;
	return sum;
}

constexpr uint32_t JobHeader      = 0xc0031500u; // DISPATCH_DIRECT
constexpr uint32_t RegisterHeader = 0xc00e7600u; // SET_SH_REG, 14 registers
constexpr uint32_t UserDataOffset = 0x240u;      // COMPUTE_USER_DATA_0
constexpr uint32_t UserDataCount  = 14;
constexpr uint32_t PointerIndex   = 12;
constexpr uint32_t JobDwords      = 5;
constexpr uint32_t RegisterDwords = 2 + UserDataCount;
constexpr uint32_t MaxRows        = 1024; // 16 KiB of constants, what every card takes as a uniform buffer

const uint32_t* Resources(uint32_t low, uint32_t high) {
	const uint64_t address = low | uint64_t {high & 0xffffu} << 32u;
	return address < 0x10000u || (address & 3u) != 0 ? nullptr : reinterpret_cast<const uint32_t*>(address);
}

bool IsJob(const uint32_t* packet, uint32_t mode) {
	return packet[0] == JobHeader && packet[1] != 0 && packet[2] == 1 && packet[3] == 1 && packet[4] == mode;
}

}

uint32_t JobRunConstantsIndex(uint64_t address) {
	if (address < 0x10000u || (address & 0xffu) != 0) return 0;
	const auto start = StartSum(address);
	for (const auto& program: Programs) {
		if (program.start == start) return program.constants_index;
	}
	return 0;
}

JobRun FindJobRun(std::span<const uint32_t> packets, std::span<const uint32_t, 16> user_data,
                  uint32_t constants_index) {
	const uint32_t     ConstantsIndex = constants_index;
	const uint32_t     ResourceDwords = constants_index + 4u;
	constexpr uint32_t Step = JobDwords + RegisterDwords;
	if (packets.size() < JobDwords + Step || !IsJob(packets.data(), 0x41u)) return {};
	const auto* first = Resources(user_data[PointerIndex], user_data[PointerIndex + 1]);
	if (first == nullptr || (first[ConstantsIndex + 1] >> 16u) != JobRunConstantBytes || first[ConstantsIndex + 2] != 1u) return {};
	JobRun run {.rows      = 1,
	            .groups    = packets[1],
	            .constants = first[ConstantsIndex] | uint64_t {first[ConstantsIndex + 1] & 0xffffu} << 32u};
	while (run.rows < MaxRows && packets.size() - run.dwords >= JobDwords + Step) {
		const auto* const registers = packets.data() + run.dwords + JobDwords;
		const auto* const job       = registers + RegisterDwords;
		if (registers[0] != RegisterHeader || registers[1] != UserDataOffset || !IsJob(job, packets[4]) ||
		    !std::equal(registers + 2, registers + 2 + PointerIndex, user_data.begin())) {
			break;
		}
		const auto* const next = Resources(registers[2 + PointerIndex], registers[3 + PointerIndex]);
		const uint64_t    want = run.constants + uint64_t {run.rows} * JobRunConstantBytes;
		if (next == nullptr || !std::equal(first, first + ConstantsIndex, next) ||
		    next[ConstantsIndex] != static_cast<uint32_t>(want) ||
		    next[ConstantsIndex + 1] != ((first[ConstantsIndex + 1] & 0xffff0000u) | static_cast<uint32_t>(want >> 32u)) ||
		    !std::equal(first + ConstantsIndex + 2, first + ResourceDwords, next + ConstantsIndex + 2)) {
			break;
		}
		run.groups  = std::max(run.groups, job[1]);
		run.last[0] = registers[2 + PointerIndex];
		run.last[1] = registers[3 + PointerIndex];
		run.dwords += Step;
		run.rows++;
	}
	return run;
}

}
