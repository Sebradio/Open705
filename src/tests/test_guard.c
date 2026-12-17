/* guard.c: "boot", "restart", "load" and "go" refused while the radio
 * transmits, is about to, or a digital mode is still sending */
#include "host.h"
#include "lib.h"
#include "../remote/guard.c"

struct radio_tx_state radio_tx;
volatile int radio_want_tx = -1, radio_tx_hold;

static void receiving(void)
{
    radio_tx.on = 0;
    radio_want_tx = -1;                 /* nothing asked, as radio_poll() leaves it */
    radio_tx_hold = 0;
}

/* @what refused with @why in its error, and nothing else said */
static void refused(const char *what, const char *why)
{
    char want[80];

    format(want, sizeof want, "no %s while %s", what, why);
    host_text_clear();
    CHECK(!remote_may_leave(what));
    CHECK(host_text_has(want));
}

int main(void)
{
    static const char *const cmds[] = { "boot", "restart", "load", "go" };

    for (int i = 0; i < 4; i++) {
        receiving();
        host_text_clear();
        CHECK(remote_may_leave(cmds[i]));
        CHECK_STR(host_text, "");       /* allowed: not a word */

        radio_tx.on = 1;                /* "tx on", a key, the PTT */
        refused(cmds[i], "transmitting");
        radio_want_tx = 0;              /* the end asked for: still on air until it is done */
        refused(cmds[i], "transmitting");

        receiving();
        radio_want_tx = 5;              /* asked, radio_poll() not there yet */
        refused(cmds[i], "about to transmit");

        receiving();
        radio_tx_hold = 1;              /* a digital mode's terminator still to go out */
        refused(cmds[i], "a digital mode is sending");
    }

    receiving();
    radio_want_tx = 0;                  /* a stop asked while receiving: nothing to wait for */
    CHECK(remote_may_leave("restart"));
    CHECK(remote_tx_busy() == 0);
    return check_done("test_guard");
}
