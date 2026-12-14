/* First control in FEEBF63C has ID 1 and three choices (FEEBEFE0).
 * FE480108/FE48015C access byte 10 of the 84-byte property. Canon's
 * setter submits its own buffer. Require an independent PropMgr echo. */
extern int canon_get_button_swap(int control);
extern void canon_set_button_swap(int control, int choice);
static volatile int confirmed_af = -1;

PROP_HANDLER(PROP_BUTTON_ASSIGNMENT)
{
    const uint8_t *data = (const uint8_t *)buf;
    confirmed_af = af_5d4_choice(data, len);
}

int cfn_get_af_button_assignment(void)
{
    int choice = confirmed_af;
    return choice >= 0 && canon_get_button_swap(1) == choice ? choice : -1;
}

static void apply_af_choice(int value, int temporary)
{
    int old = cfn_get_af_button_assignment();
    if (old < 0 || old == value || value < 0 || value > 2 ||
        streq(get_current_task_name(), "PropMgr")) return;
    confirmed_af = -1;
    canon_set_button_swap(1, value);
    for (int i = 0; i < 25 && confirmed_af < 0; i++) msleep(20);
    /* The GUI setter updates its local byte before it submits the
     * property. Undo an unacknowledged change if it is still ours. */
    if (temporary && confirmed_af < 0 && canon_get_button_swap(1) == value)
        canon_set_button_swap(1, old);
}

void cfn_set_af_button(int value)
{
    apply_af_choice(value, 0);
}

static int saved_af = -1;
static int requested_af = -1;

static void assign_af_5d4(int choice)
{
    if (ml_shutdown_requested) return;
    lens_wait_readytotakepic(64);
    int old = cfn_get_af_button_assignment();
    if (ml_shutdown_requested || old < 0 || old == choice) return;
    if (saved_af < 0) saved_af = old;
    requested_af = choice;
    apply_af_choice(choice, 1);
}

void assign_af_button_to_halfshutter(void) { assign_af_5d4(AF_BTN_HALFSHUTTER); }
void assign_af_button_to_star_button(void) { assign_af_5d4(AF_BTN_STAR); }

void restore_af_button_assignment(void)
{
    if (saved_af < 0) return;
    int current = cfn_get_af_button_assignment();
    if (current < 0) return;
    /* Preserve an intervening change made from Canon's menu. */
    if (current == requested_af) cfn_set_af_button(saved_af);
    if (current != requested_af || cfn_get_af_button_assignment() == saved_af)
        saved_af = requested_af = -1;
}

void restore_af_button_assignment_at_shutdown(void)
{
    restore_af_button_assignment();
}

int lens_setup_af(int should_af)
{
    ASSERT(should_af != AF_DONT_CHANGE);
    if (ml_shutdown_requested) return -1;
    if (is_manual_focus()) return 0;
    if (should_af != AF_ENABLE && should_af != AF_DISABLE) return -1;
    int choice = should_af == AF_ENABLE ? AF_BTN_HALFSHUTTER : AF_BTN_STAR;
    assign_af_5d4(choice);
    return cfn_get_af_button_assignment() == choice ? 1 : -1;
}
