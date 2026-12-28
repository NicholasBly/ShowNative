#include "graphics/host_gpu/renderer/jobRuns.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using namespace Libs::Graphics;

int g_failures = 0;

void Check(bool condition, const char* what) {
	if (condition) return;
	std::fprintf(stderr, "FAILED: %s\n", what);
	g_failures++;
}

// Jobs as the game writes them: the resources of each go down in memory, their constants go up.
struct Game {
	std::array<std::array<uint32_t, 12>, 1100> resources {};
	std::array<uint32_t, 16>                   user_data {};
	std::vector<uint32_t>                      packets;
	uint32_t                                   constants_index = 8;

	static constexpr uint64_t Constants = 0x20b39a7e0ull;

	explicit Game(uint32_t count) {
		for (uint32_t i = 0; i < 12; i++) user_data[i] = 0x1000u + i;
		for (uint32_t i = 0; i < count; i++) {
			const uint64_t constants = Constants + i * 16u;
			resources[i] = {0x8117be70u, 0x1c0013u, 0x1d8cu, 0x4cfacu, 0xb399ad0u, 0x100002u, 1u, 0x4dfacu,
			                static_cast<uint32_t>(constants), 0x100000u | static_cast<uint32_t>(constants >> 32u), 1u, 0x4dfacu};
			if (i == 0) {
				Point(user_data.data(), i);
			} else {
				packets.insert(packets.end(), {0xc00e7600u, 0x240u});
				packets.insert(packets.end(), user_data.begin(), user_data.begin() + 12);
				packets.insert(packets.end(), {0u, 0u});
				Point(packets.data() + packets.size() - 14, i);
			}
			packets.insert(packets.end(), {0xc0031500u, 1u + i % 7u, 1u, 1u, 0x41u});
		}
	}
	void Point(uint32_t* registers, uint32_t job) {
		const auto address = reinterpret_cast<uint64_t>(resources[job].data());
		registers[12]      = static_cast<uint32_t>(address);
		registers[13]      = static_cast<uint32_t>(address >> 32u);
	}
	uint32_t* Registers(uint32_t job) { return packets.data() + 5 + (job - 1) * 21; }
	[[nodiscard]] JobRun Find() const { return FindJobRun(packets, user_data, constants_index); }
};

void WholeRun() {
	Game       game(20);
	const auto run = game.Find();
	Check(run && run.rows == 20, "all jobs of the run are found");
	Check(run.groups == 7, "the most groups of any job");
	Check(run.constants == Game::Constants, "the constants of the first job");
	Check(run.dwords + 5 == game.packets.size(), "the run ends with the packets");
	const auto last = reinterpret_cast<uint64_t>(game.resources[19].data());
	Check(run.last[0] == static_cast<uint32_t>(last) && run.last[1] == static_cast<uint32_t>(last >> 32u), "the registers after the run");
	game.packets.push_back(0xc0036300u);
	Check(game.Find().rows == 20, "another packet ends the run");
	Check(Game(1100).Find().rows == 1024, "a run has its limit");
	Check(!Game(1).Find(), "one job is no run");
}

// The other program: what it writes, then its constants.
void ShortResources() {
	Game game(9);
	for (auto& job: game.resources) std::copy(job.begin() + 8, job.end(), job.begin() + 4);
	game.constants_index = 4;
	Check(game.Find().rows == 9 && game.Find().constants == Game::Constants, "a run of jobs with fewer resources");
	game.resources[5][2]++;
	Check(game.Find().rows == 5, "another size of what it writes ends the run");
	alignas(256) std::array<uint32_t, 64> code {};
	Check(JobRunConstantsIndex(reinterpret_cast<uint64_t>(code.data())) == 0, "other programs");
}

void RunsEnd() {
	const auto rows = [](auto change) {
		Game game(10);
		change(game);
		return game.Find().rows;
	};
	Check(rows([](Game& g) { g.Registers(4)[2 + 4] ^= 1u; }) == 4, "other points to read");
	Check(rows([](Game& g) { g.resources[4][0] ^= 16u; }) == 4, "another place to write to");
	Check(rows([](Game& g) { g.resources[4][4] ^= 16u; }) == 4, "another flag");
	Check(rows([](Game& g) { g.resources[4][8] += 16u; }) == 4, "constants that do not follow");
	Check(rows([](Game& g) { g.resources[4][10] = 2u; }) == 4, "more constants");
	Check(rows([](Game& g) { g.Registers(4)[16 + 2] = 2u; }) == 4, "groups in a second direction");
	Check(rows([](Game& g) { g.Registers(4)[16 + 1] = 0u; }) == 4, "a job without groups");
	Check(rows([](Game& g) { g.Registers(4)[16] |= 1u; }) == 4, "a job that may be left out");
	Check(rows([](Game& g) { g.packets.resize(g.packets.size() - 1); }) == 9, "a packet that is cut off");
	Check(rows([](Game& g) { g.packets[4] = 0x61u; }) == 0, "another way to count groups");
	Check(rows([](Game& g) { g.resources[0][10] = 2u; }) == 0, "a first job with more constants");
}

}

int main() {
	WholeRun();
	ShortResources();
	RunsEnd();
	if (g_failures == 0) std::puts("kyty_shim_job_runs: ok");
	return g_failures == 0 ? 0 : 1;
}
