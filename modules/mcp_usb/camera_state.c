#include "mcp_priv.h"

void mcp_refresh_identity(void)
{
    char serial[32], boot[32], unused[48];
    plat_identity(unused, sizeof(unused), serial, sizeof(serial), unused, sizeof(unused),
                  unused, sizeof(unused), unused, sizeof(unused), boot, sizeof(boot));
    strncpy(mcp_device_id, serial[0] ? serial : "camera-5d4", sizeof(mcp_device_id) - 1);
    if (!mcp_boot_id[0])
        strncpy(mcp_boot_id, boot, sizeof(mcp_boot_id) - 1);
}
