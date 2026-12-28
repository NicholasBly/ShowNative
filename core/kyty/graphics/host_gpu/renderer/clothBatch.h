#ifndef KYTY_GRAPHICS_HOST_GPU_RENDERER_CLOTHBATCH_H_
#define KYTY_GRAPHICS_HOST_GPU_RENDERER_CLOTHBATCH_H_

#include "graphics/host_gpu/renderer/hairBatch.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace Libs::Graphics {

// The game moves the cloth of one player after the other: a table of what the cloth may bump into, then about ten times
// a copy of the points and a small job that moves them, then the normals. Every job waits for the one before it, so the
// card is nearly empty meanwhile, and all players share the memory of the table and of the copy. Here each player gets
// memory of its own for these two, which lets the executor hold the jobs back and run the same step of all players side
// by side. The table is made at its place: it reads pictures that are drawn anew for every player.
struct ClothStep {
	uint16_t step  = 0;     // of its player: held back until the others are there too; 0: done at its place
	bool     flush = false; // what is held back must be done before this operation
	bool     passes = false; // a callback that does not touch what the held jobs use
	uint64_t low    = 0; // a held job writes between these
	uint64_t high   = 0;
};

// Used by the thread that prepares the operations, in their order.
class ClothScratch {
public:
	static constexpr uint16_t LastStep      = 255;
	static constexpr uint64_t TableProgram  = 0x6251305cf5606697ull;
	static constexpr uint64_t CopyProgram   = 0x879fcc60f6c7f6b0ull;
	static constexpr uint64_t MoveProgram   = 0x82196ac2a99288d9ull;
	static constexpr uint64_t FinishProgram = 0x800ddb09166394f0ull;

	// For every job: its stage and its program's hash (none and 0: it could not be prepared), and where the program is.
	// The jobs of a player whose table moved all move with it.
	[[nodiscard]] HairMove NoteJob(const ShaderStageRuntime* stage, uint64_t hash, uint64_t program, ClothStep& step);
	[[nodiscard]] bool     Active() const noexcept { return m_move.Active(); }
	void                   Forget() noexcept { m_move = {}; }

private:
	enum class Role : uint8_t { Other, Table, Copy, Move, Finish };

	static constexpr uint64_t Align       = 64ull << 10u;
	static constexpr uint64_t CopyReserve = 1ull << 20u;

	[[nodiscard]] Role RoleOf(uint64_t hash, uint64_t program);

	uint64_t                           m_used       = 0;
	uint64_t                           m_copy_begin = 0; // where the game keeps the copy, from the player before
	uint64_t                           m_copy_end   = 0;
	uint16_t                           m_step       = 0;
	bool                               m_failed     = false; // there is no memory
	HairMove                           m_move; // of the present player, none: its cloth stays where the game has it
	std::unordered_map<uint64_t, Role> m_roles;
};

// The memory that held cloth jobs use, to find out who has to wait for them.
class ClothMemory {
public:
	struct Range {
		uint64_t begin = 0;
		uint64_t end   = 0;
	};

	void               Clear() noexcept;
	[[nodiscard]] bool Empty() const noexcept { return m_read.empty() && m_written.empty(); }
	// The buffers of a held job, after they moved.
	Range              Add(const ShaderStageRuntime& stage); // returns what it writes
	// What a held label writes.
	void               AddWritten(uint64_t address, uint64_t bytes);
	// Whether the job uses what the held ones write, or writes what they use.
	[[nodiscard]] bool Touches(const ShaderStageRuntime& stage) const;

private:
	std::vector<Range> m_read;
	std::vector<Range> m_written;
};

}

#endif
