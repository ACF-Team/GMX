// The advanced video options have two rows about DirectX: labels from gameui_*.txt, and values GameUI.dll has in it

#include "vgui/renderer_text.h"
#include "vgui/gmx_vgui.h"
#include "vgui/status.h"

#include "tier1/strtools.h"
#include "vgui/ILocalize.h"
#include "vgui_controls/Controls.h"

#include <string.h>
#include <string>
#include <windows.h>

// last include
#include "tier0/memdbgon.h"

namespace
{
	bool RenameLabel(const char* token)
	{
		ILocalize* localize = g_pVGuiLocalize;
		const StringIndex_t index = localize->FindIndex(token);
		if (index == INVALID_LOCALIZE_STRING_INDEX)
			return false;
		std::wstring text = localize->GetValueByIndex(index);
		const std::wstring from = L"DirectX";
		const size_t at = text.find(from);
		if (at == std::wstring::npos)
			return false;
		text.replace(at, from.size(), L"Vulkan");
		localize->SetValueByIndex(index, &text[0]);
		return true;
	}

	// GameUI's own literal, in the same place
	bool ReplaceLiteral(HMODULE module, const char* from, const char* to)
	{
		char* base = reinterpret_cast<char*>(module);
		const IMAGE_NT_HEADERS* headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
		const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(headers);
		const size_t size = strlen(from) + 1;
		if (strlen(to) + 1 > size)
			return false;
		for (int i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
		{
			if (memcmp(section->Name, ".rdata", 7))
				continue;
			char* at = base + section->VirtualAddress;
			for (char* end = at + section->Misc.VirtualSize - size; at <= end; ++at)
			{
				if (memcmp(at, from, size))
					continue;
				DWORD old;
				if (!VirtualProtect(at, size, PAGE_READWRITE, &old))
					return false;
				memcpy(at, to, strlen(to) + 1);
				VirtualProtect(at, size, old, &old);
				return true;
			}
		}
		return false;
	}
}

bool InstallRendererText()
{
	int installed[2], card[2];
	if (!host->vulkan(installed, card))
		return true;
	HMODULE gameUI = GetModuleHandleA("GameUI.dll");
	if (!gameUI || !g_pVGuiLocalize)
		return false;

	char software[16], hardware[16];
	V_snprintf(software, sizeof(software), "Vulkan v%d.%d", installed[0], installed[1]);
	V_snprintf(hardware, sizeof(hardware), "Vulkan v%d.%d", card[0], card[1]);
	bool all = RenameLabel("GameUI_DX_Installed");
	all &= RenameLabel("GameUI_DX_Level");
	// two formats and a text. What they're given isn't used
	all &= ReplaceLiteral(gameUI, "DirectX v%d.%d", software);
	all &= ReplaceLiteral(gameUI, "DirectX v%.1f", hardware);
	all &= ReplaceLiteral(gameUI, "DirectX v9.0+", hardware);
	return all;
}
