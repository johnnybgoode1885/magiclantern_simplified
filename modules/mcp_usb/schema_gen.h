#ifndef MCP_SCHEMA_GEN_H
#define MCP_SCHEMA_GEN_H
struct mcp_tool_desc {
    const char *name;
    const char *description;
    const char *schema;
    int risk;
    int profile;
    int host_only;
    int read_only;
    int destructive;
    int idempotent;
};
extern const struct mcp_tool_desc mcp_tools[];
extern const int mcp_tool_count;
#endif
