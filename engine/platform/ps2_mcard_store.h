/* Memory card images on the host (DEC-035): one raw 8 MB file per card
 * (cardN.ps2) in a per-user data directory. The original file is never
 * changed unless the card is written, and it is replaced atomically. */
#ifndef PS2_MCARD_STORE_H
#define PS2_MCARD_STORE_H

#include "runtime/ps2_mcard.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS2_MCS_OK = 0,
    PS2_MCS_CREATED = 1,     /* no file: a formatted empty card was created and saved */
    PS2_MCS_ERR_PATH = -1,   /* directory could not be found or created, path too long */
    PS2_MCS_ERR_IO = -2,     /* read or write error */
    PS2_MCS_ERR_SIZE = -3,   /* the file is not an 8 650 752-byte image (left untouched) */
    PS2_MCS_ERR_MEMORY = -4,
};

/* Default directory: $XDG_DATA_HOME/ps2-native/memcards, else
 * $HOME/.local/share/ps2-native/memcards (Linux); %APPDATA%\ps2-native\memcards
 * (Windows). Returns 0 if it cannot be determined. Not created here. */
int ps2_mcard_default_dir(char* out, size_t n);
/* Path of card `port` in dir (dir/card<port>.ps2); 0 if too long. */
int ps2_mcard_path(const char* dir, int port, char* out, size_t n);
/* Loads dir/card<port>.ps2; if it does not exist, creates dir (one level of
 * parents per component), formats a new card dated *now and saves it. */
int ps2_mcard_load_or_create(Ps2McCard* c, const char* dir, int port, const Ps2McTime* now);
/* Writes the image to path through a temporary file, then renames it. */
int ps2_mcard_save(Ps2McCard* c, const char* path);
/* The host's clock (UTC) shifted to JST (UTC+9), the clock of a Japanese
 * console ⚠ (the RTC of the target game's region). */
void ps2_mcard_now(Ps2McTime* t);

#ifdef __cplusplus
}
#endif
#endif
