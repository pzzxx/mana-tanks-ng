#pragma once

#include <array>

namespace BoneLists
{
	struct Entry
	{
		const char* display;
		const char* morph;
	};

	inline constexpr std::array Entries{
		Entry{ "NPC L PreBreast", "NPC L PreBreast" },
		Entry{ "NPC L Breast", "NPC L Breast" },
		Entry{ "NPC L Breast01", "NPC L Breast01" },
		Entry{ "NPC L ScaleBreast", "NPC L ScaleBreast" },
		Entry{ "NPC R PreBreast", "NPC R PreBreast" },
		Entry{ "NPC R Breast", "NPC R Breast" },
		Entry{ "NPC R Breast01", "NPC R Breast01" },
		Entry{ "NPC R ScaleBreast", "NPC R ScaleBreast" },

		Entry{ "NPC L PreButt0", "NPC L PreButt0" },
		Entry{ "NPC L PreButt", "NPC L PreButt" },
		Entry{ "NPC L Butt", "NPC L Butt" },
		Entry{ "NPC L ScaleButt", "NPC L ScaleButt" },
		Entry{ "NPC R PreButt0", "NPC R PreButt0" },
		Entry{ "NPC R PreButt", "NPC R PreButt" },
		Entry{ "NPC R Butt", "NPC R Butt" },
		Entry{ "NPC R ScaleButt", "NPC R ScaleButt" },

		Entry{ "NPC Belly", "NPC Belly" },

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

		Entry{ "NPC L Vagina01", "NPC L Vagina01" },
		Entry{ "NPC L Vagina02", "NPC L Vagina02" },
		Entry{ "NPC L Vagina03", "NPC L Vagina03" },
		Entry{ "NPC R Vagina01", "NPC R Vagina01" },
		Entry{ "NPC R Vagina02", "NPC R Vagina02" },
		Entry{ "NPC R Vagina03", "NPC R Vagina03" },
		Entry{ "NPC L Pussy01", "NPC L Pussy01" },
		Entry{ "NPC L Pussy02", "NPC L Pussy02" },
		Entry{ "NPC R Pussy01", "NPC R Pussy01" },
		Entry{ "NPC R Pussy02", "NPC R Pussy02" },

		Entry{ "NPC Anus Deep1", "NPC Anus Deep1" },
		Entry{ "NPC Anus Deep2", "NPC Anus Deep2" },
		Entry{ "NPC LT Anus1", "NPC LT Anus1" },
		Entry{ "NPC LT Anus2", "NPC LT Anus2" },
		Entry{ "NPC RT Anus1", "NPC RT Anus1" },
		Entry{ "NPC RT Anus2", "NPC RT Anus2" },
		Entry{ "NPC LB Anus1", "NPC LB Anus1" },
		Entry{ "NPC LB Anus2", "NPC LB Anus2" },
		Entry{ "NPC RB Anus1", "NPC RB Anus1" },
		Entry{ "NPC RB Anus2", "NPC RB Anus2" },
	};

	static_assert(Entries.size() == 47);
}
