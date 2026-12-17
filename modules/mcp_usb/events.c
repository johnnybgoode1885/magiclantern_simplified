#include "mcp_priv.h"

void mcp_event_push(int kind, const char *text)
{
    int idx;
    if (mcp_event_count == MCP_EVENTS) {
        mcp_event_overflow = 1;
        mcp_event_head = (mcp_event_head + 1) % MCP_EVENTS;
        mcp_event_count--;
    }
    idx = (mcp_event_head + mcp_event_count) % MCP_EVENTS;
    mcp_events[idx].kind = kind;
    mcp_events[idx].ms = plat_now_ms();
    mcp_events[idx].seq = ++mcp_event_seq;
    strncpy(mcp_events[idx].text, text ? text : "", 79);
    mcp_events[idx].text[79] = 0;
    mcp_event_count++;
}

int mcp_event_first(uint32_t after_seq, int *gap)
{
    int i;
    int oldest;
    if (gap) *gap = 0;
    if (mcp_event_count <= 0) return -1;
    oldest = mcp_event_head % MCP_EVENTS;
    if (gap && mcp_events[oldest].seq > after_seq + 1) *gap = 1;
    for (i = 0; i < mcp_event_count; i++) {
        int idx = (mcp_event_head + i) % MCP_EVENTS;
        if (mcp_events[idx].seq > after_seq) return i;
    }
    return -1;
}
