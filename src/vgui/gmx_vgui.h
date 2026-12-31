#pragma once

/* Between gmx.dll and gmx_vgui.dll, the game client's part built against the Source SDK (VGUI2's own controls).
   Plain C: the two build with different flags and C runtimes */

#define GMX_VGUI_VERSION 3

#ifdef __cplusplus
extern "C" {
#endif

/* What the server being joined, or last joined, is */
enum GmxVguiServer
{
	/* the game's own level, or no remote server */
	gmxVguiLocal,
	gmxVguiChecking,
	gmxVguiGmx,
	gmxVguiStock,
	/* turned away: its network version is newer than ours */
	gmxVguiNewer,
	/* turned away: older */
	gmxVguiOlder,
	/* turned away: GMX maps need Vulkan, and the game draws with Direct3D 9 */
	gmxVguiNoVulkan,
};

struct GmxVguiHost
{
	int version;
	int (*server)(void);
	/* the server's network version, when it's GMX */
	unsigned (*serverNetwork)(void);
	unsigned network;
	void (*log)(const char* message);
	/* major and minor version of the installed Vulkan and of the card's. 0 when the game draws with Direct3D 9 */
	int (*vulkan)(int installed[2], int card[2]);
	/* the card's name, and its own memory in bytes or 0 for a processor's. 0 when the game draws with Direct3D 9 */
	int (*card)(char* name, int size, long long* memory);
	/* what a quality setting is picked as for this PC. 0 for one that isn't */
	int (*picked)(const char* setting, float* value);
};

/* Exported as GmxVguiInstall. Main thread, once VGUI is up: the server's GMX status in the loading and disconnect
   dialogs, Vulkan and GMX's quality settings in the video options. 0 if it couldn't */
typedef int (*GmxVguiInstallFn)(const struct GmxVguiHost* host);

#ifdef __cplusplus
}
#endif
