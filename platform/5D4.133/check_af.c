/* Host simulation of the GUI cache and independently delivered MPU ack. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "include/platform/port_helpers.h"

#define PROP_HANDLER(x) static void ack(uint32_t *buf, unsigned len)
#define ASSERT assert
#define streq(a,b) (!strcmp(a,b))
#define AF_BTN_HALFSHUTTER 0
#define AF_BTN_STAR 2
#define AF_ENABLE 1
#define AF_DISABLE 0
#define AF_DONT_CHANGE -1
static int ml_shutdown_requested, choice, writes, manual, respond = 1;
static int is_manual_focus(void) { return manual; }
static void msleep(int ms) { (void)ms; }
static void lens_wait_readytotakepic(int timeout) { (void)timeout; }
static const char *get_current_task_name(void) { return "Shoot"; }
#include "af_button.inc"

int canon_get_button_swap(int id)
{
    assert(id == 1);
    return choice;
}

void canon_set_button_swap(int id, int value)
{
    assert(id == 1);
    choice = value;
    writes++;
    uint32_t data[21] = {0};
    ((uint8_t *)data)[10] = value;
    if (respond) ack(data, 82);
}

int main(void)
{
    assert(lens_setup_af(AF_DISABLE) < 0 && !writes);
    uint32_t data[21] = {0};
    ack(data, 82);
    manual = 1;
    assert(!lens_setup_af(AF_DISABLE) && !writes);
    manual = 0;
    assert(lens_setup_af(AF_DISABLE) == 1 && choice == 2 && confirmed_af == 2);
    restore_af_button_assignment();
    assert(choice == 0 && writes == 2);
    assign_af_button_to_star_button();
    canon_set_button_swap(1, 1);
    restore_af_button_assignment();
    assert(choice == 1 && writes == 4);
    assert(lens_setup_af(AF_ENABLE) == 1 && choice == 0);
    ml_shutdown_requested = 1;
    restore_af_button_assignment_at_shutdown();
    assert(choice == 1 && writes == 6);
    ml_shutdown_requested = 0;
    respond = 0;
    assert(lens_setup_af(AF_DISABLE) < 0);
    assert(choice == 1 && writes == 8 && cfn_get_af_button_assignment() < 0);
}
