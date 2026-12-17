#pragma once
/* Canon 5D4.133 button parameters. Decode one physical event regardless of
 * event->arg. Joystick is a fallback when exposure owns the dials. */
static unsigned shortcut_key(unsigned param) {
    static const unsigned keys[]={MODULE_KEY_WHEEL_UP,MODULE_KEY_WHEEL_DOWN,
        MODULE_KEY_WHEEL_LEFT,MODULE_KEY_WHEEL_RIGHT,MODULE_KEY_PRESS_SET,MODULE_KEY_UNPRESS_SET};
    if(param<6) return keys[param];
    if(param==0x32) return MODULE_KEY_WHEEL_RIGHT;
    if(param==0x33) return MODULE_KEY_WHEEL_LEFT;
    return 0;
}
struct shortcut { unsigned held,turned,pressed,release_due; };
enum action { PASS, EAT, NEXT, PREV, COMPARE };
static enum action action_for(struct shortcut *s,unsigned key,int ready,unsigned now) {
    if(key==MODULE_KEY_UNPRESS_SET && s->release_due) {
        int compare=ready && s->held && !s->turned && now-s->pressed<500;
        *s=(struct shortcut){0};
        return compare ? COMPARE:EAT;
    }
    if(!ready || (s->held && now-s->pressed>8000)) {
        s->held=0;
        return PASS;
    }
    if(key==MODULE_KEY_PRESS_SET) {
        if(!s->held) *s=(struct shortcut){1,0,now,1};
        return EAT;
    }
    if(!s->held) return PASS;
    switch(key) {
        case MODULE_KEY_WHEEL_UP: case MODULE_KEY_WHEEL_LEFT: s->turned=1;return PREV;
        case MODULE_KEY_WHEEL_DOWN: case MODULE_KEY_WHEEL_RIGHT: s->turned=1;return NEXT;
        default:return PASS;
    }
}
static int advance(int current,int step,int count) {
    if(current>=count) return step>0?0:count-1;
    return (current+count+step)%count;
}
