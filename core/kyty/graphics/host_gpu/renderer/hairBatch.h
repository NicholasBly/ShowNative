#ifndef KYTY_GRAPHICS_HOST_GPU_RENDERER_HAIRBATCH_H_
#define KYTY_GRAPHICS_HOST_GPU_RENDERER_HAIRBATCH_H_

#include "graphics/shader/shader.h"

#include <atomic>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Libs::Graphics {

// The game builds the hair of every head in the same scratch memory: build one head, draw it, wait, build the next
// one. So the card can never work on two heads at once. Here each head of a run gets scratch memory of its own, which
// lets the executor record the jobs of all heads first and their draws after them.
struct HairMove {
	enum class Kind : uint8_t { None, Job, FirstJob, Draw, Cloth };

	uint64_t low   = 0; // the scratch memory of the head as the game knows it
	uint64_t high  = 0;
	uint64_t delta = 0; // where it is instead
	uint64_t low2   = 0; // a second range that moves elsewhere, for cloth
	uint64_t high2  = 0;
	uint64_t delta2 = 0;
	uint64_t rows_constants = 0; // the constants of a run of jobs that became one, see JobRun
	uint32_t rows   = 0;
	Kind     kind   = Kind::None;

	[[nodiscard]] bool     Active() const noexcept { return kind != Kind::None || rows != 0; }
	[[nodiscard]] bool     IsJob() const noexcept { return kind == Kind::Job || kind == Kind::FirstJob; }
	[[nodiscard]] bool     Holds(uint64_t address) const noexcept { return (address >= low && address < high) || (address >= low2 && address < high2); }
	[[nodiscard]] uint64_t Moved(uint64_t address) const noexcept { return address >= low && address < high ? address + delta : address >= low2 && address < high2 ? address + delta2 : address; }
	// Begin and end of the memory of a buffer, or zeros.
	[[nodiscard]] static std::pair<uint64_t, uint64_t> BufferRange(const ShaderRecompiler::IR::DescriptorValue& descriptor) noexcept;
	// Copies the resources of the stage to storage with the new addresses and lets the stage use the copy.
	// For resources that belong to one operation only: gives them the new addresses.
	void MoveOwned(const ShaderStageRuntime& stage) const;
	// Does nothing where the addresses are new already.
	void Apply(ShaderStageRuntime& stage, ShaderRecompiler::IR::ResourceSnapshot& storage) const;
};

// Used by the thread that prepares the operations, in their order.
class HairScratch {
public:
	// Whether a job builds hair: several programs do, for one head even, and all of them write a list of strands, the
	// points along them and the triangles between those. No other job of the title writes such a set.
	[[nodiscard]] static bool Builds(const ShaderStageRuntime& stage) noexcept;

	using Allocator = uint64_t (*)(uint64_t bytes); // an address the GPU can use, 0 when there is none
	static void SetAllocator(Allocator allocator) noexcept;
	// Asks for the memory, once for all users, from the thread that prepares the operations. 0: there is none.
	static uint64_t Allocate();
	// The memory of the heads: begin and end, or zeros. Only the GPU reads or writes it.
	[[nodiscard]] static std::pair<uint64_t, uint64_t> Region() noexcept {
		const auto begin = s_region.load(std::memory_order_acquire);
		return {begin, begin != 0 ? begin + Size : 0};
	}
	// The end of it is for the cloth of the players, see ClothScratch.
	[[nodiscard]] static std::pair<uint64_t, uint64_t> ClothRegion() noexcept {
		const auto [begin, end] = Region();
		return {end != 0 ? end - ClothSize : 0, end};
	}

	// A job of a program that builds hair. No stage: it could not be prepared, what it writes is not known.
	[[nodiscard]] HairMove NoteJob(const ShaderStageRuntime* stage, bool sync);
	void                   NoteOtherJob(const ShaderStageRuntime* stage);
	// Whether the program at this address is known to build hair, for jobs that could not be prepared.
	[[nodiscard]] bool     KnownBuilder(uint64_t address) const { return m_builders.contains(address); }
	void                   NoteBuilder(uint64_t address) { m_builders.insert(address); }
	[[nodiscard]] bool     Active() const noexcept { return m_move.high != 0; }
	// Whether a draw with these programs has to be prepared, because it reads the scratch memory or may read it.
	[[nodiscard]] bool     MustPrepare(uint64_t vertex, uint64_t pixel) const;
	// No stages: the draw could not be prepared.
	[[nodiscard]] HairMove NoteDraw(uint64_t vertex, uint64_t pixel, std::span<const ShaderStageRuntime* const> stages,
	                                uint64_t index_address);
	void                   NoteDrawn() noexcept {
		m_drawn = true;
		m_others.clear();
	}
	void                   EndRun() noexcept { m_run = false; }
	void                   Forget() noexcept;

private:
	static constexpr uint64_t Size  = 256ull << 20u;
	static constexpr uint64_t Align = 64ull << 10u;
	static constexpr uint64_t ClothSize = 32ull << 20u;
	static constexpr uint64_t HeadSize  = Size - ClothSize;
	static constexpr size_t   MaxOthers = 256;

	static inline std::atomic<uint64_t> s_region {0};

	[[nodiscard]] bool WrittenByOthers(uint64_t begin, uint64_t end) const noexcept;

	uint64_t                           m_base   = 0;
	uint64_t                           m_used   = 0;
	bool                               m_failed = false;
	bool                               m_drawn  = false; // since the last job: the next one belongs to another head
	bool                               m_run    = false;
	HairMove                           m_move; // of the present head, none: it stays where the game has it
	std::vector<std::pair<uint64_t, uint64_t>> m_others; // what other jobs wrote since the last draw
	std::unordered_map<uint64_t, bool> m_readers;
	std::unordered_set<uint64_t>       m_builders;
};

}

#endif
