/* Leaving the program while the radio transmits.
 *
 * "boot" and "restart" jump to a new BOOT.BIN with the interrupts off, and
 * "go" calls code sent with "load": from the jump on, nothing of this
 * program runs any more, and that includes what ends a transmission (the
 * PTT let go, its time limit, the PA's protection, all in radio_poll()).
 * The radio would go on transmitting under a program that knows nothing
 * of it. Over Wi-Fi these come from somewhere the operator may not see,
 * so they are refused while the radio transmits, or is about to (asked
 * to, by "tx on" or a key, or held on for a digital mode's tail); they
 * work again once it receives. "put" only writes the card and is not
 * refused: the new program starts with the next "restart". */
#include "radio.h"
#include "remote.h"

const char *remote_tx_busy(void)
{
    if (radio_tx.on)
        return "transmitting";
    if (radio_want_tx > 0)
        return "about to transmit";
    if (radio_tx_hold)
        return "a digital mode is sending";
    return 0;
}

int remote_may_leave(const char *what)
{
    const char *why = remote_tx_busy();

    if (why)
        fail("no %s while %s", what, why);
    return !why;
}
