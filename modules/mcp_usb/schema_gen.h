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
/* Schemas are stored compact: byte N in 1..31 stands for mcp_schema_tokens[N]. */
extern const char *const mcp_schema_tokens[];
extern const int mcp_schema_token_count;
#define MCP_SCHEMA_MAX 704
#endif
