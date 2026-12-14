#pragma once

#include <array>

namespace BoneLists
{
	struct Entry
	{
		const char* display;
		const char* morph;
	};

	// Dropdown choices are limited to the areas not already covered well by morphs.
	inline constexpr std::array Entries{
		Entry{ "NPC GenitalsBase [GenBase]", "NPC GenitalsBase [GenBase]" },
		Entry{ "NPC GenitalsScrotum [GenScrot]", "NPC GenitalsScrotum [GenScrot]" },
		Entry{ "NPC L GenitalsScrotum [LGenScrot]", "NPC L GenitalsScrotum [LGenScrot]" },
		Entry{ "NPC R GenitalsScrotum [RGenScrot]", "NPC R GenitalsScrotum [RGenScrot]" },
		Entry{ "NPC Genitals01 [Gen01]", "NPC Genitals01 [Gen01]" },
		Entry{ "NPC Genitals02 [Gen02]", "NPC Genitals02 [Gen02]" },
		Entry{ "NPC Genitals03 [Gen03]", "NPC Genitals03 [Gen03]" },
		Entry{ "NPC Genitals04 [Gen04]", "NPC Genitals04 [Gen04]" },
		Entry{ "NPC Genitals05 [Gen05]", "NPC Genitals05 [Gen05]" },
		Entry{ "NPC Genitals06 [Gen06]", "NPC Genitals06 [Gen06]" },
	};

	static_assert(Entries.size() == 10);

}
