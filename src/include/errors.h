/* Error codes: functions return 0 or one of these (lib.c: error_name). */
#ifndef ERRORS_H
#define ERRORS_H

enum {
    E_NOCARD = -1, E_TIMEOUT = -2, E_CARD = -3, E_BUSY = -4, E_UNUSABLE = -5,
    E_NOFS = -6, E_FAT12 = -7, E_NOFILE = -8, E_TOOBIG = -9, E_CHAIN = -10, E_EMPTY = -11,
    E_FULL = -12, E_DIRFULL = -13, E_VERIFY = -14,
};

const char *error_name(int e);

#endif
