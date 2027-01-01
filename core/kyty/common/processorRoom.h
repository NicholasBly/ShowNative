#pragma once

#include <cstdint>

namespace Common {

// Says whether the computer has processors to spare. Gives in at once and comes back only after a while, so that a
// load that comes and goes does not make it change its mind all the time. What others use is averaged over a few notes:
// next to a game the driver and the system use half a processor, with moments of two.
class ProcessorRoom {
public:
	static constexpr double   FewestFree = 2.0;
	static constexpr double   MostOthers = 1.25;
	static constexpr uint32_t CalmNotes  = 10;

	// How many processors were free and how many other programs used since the last time.
	bool Note(double free, double others) noexcept {
		m_others += (others - m_others) * 0.25;
		if (free < FewestFree || m_others > MostOthers) {
			m_calm  = 0;
			m_spare = false;
		} else if (!m_spare && ++m_calm >= CalmNotes) {
			m_spare = true;
		}
		return m_spare;
	}

private:
	double   m_others = 0.0;
	uint32_t m_calm   = 0;
	bool     m_spare  = false;
};

}
