#include "mcp_priv.h"

void mcp_refresh_identity(void)
{
    char model[32], serial[32], fw[32], mlver[48], build[48], boot[32];
    plat_identity(model, sizeof(model), serial, sizeof(serial), fw, sizeof(fw),
                  mlver, sizeof(mlver), build, sizeof(build), boot, sizeof(boot));
    strncpy(mcp_device_id, serial[0] ? serial : "camera-5d4", sizeof(mcp_device_id) - 1);
    if (!mcp_boot_id[0])
        strncpy(mcp_boot_id, boot, sizeof(mcp_boot_id) - 1);
}
