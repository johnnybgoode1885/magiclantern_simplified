/** 
 * Routines for custom file prefix (e.g. IMG_1234.CR2 -> ABCD1234.CR2)
 **/

#include "dryos.h"
#include "bmp.h"
#include "property.h"
#include "lens.h"
#include "propvalues.h"

static char file_prefix[8] = "IMG_";
static char old_prefix[8] = "IMG_";
static int custom_file_prefix = 0;
static int prop_handler_check = 0;
static int check_key = 0;

#ifdef CONFIG_5D4
/* Here PROP_FILE_PREFIX is the factory code (e.g. "AB1C"), one of three
 * choices in Canon's File name menu. The block is at 0xB310: factory code,
 * user setting 1 (+8) and user setting 2 (+16). FE5CDD5E..FE5CDDB6 picks
 * one from PROP_SELECTED_FILE_PREFIX. User setting 2 has three characters
 * and Canon adds the image size. Leave prop_handler_check unset, so
 * file_prefix_set can never overwrite the factory code. */
static char user_prefix[2][8];
static int selected_prefix = 0;

static void read_prefix(char *dest, const void *buf, unsigned len)
{
    char copy[8] = "";
    memcpy(copy, buf, MIN(len, sizeof(copy) - 1));
    memcpy(dest, copy, sizeof(copy));
}

PROP_HANDLER(PROP_FILE_PREFIX)          { read_prefix(file_prefix, buf, len); }
PROP_HANDLER(PROP_USER_FILE_PREFIX)     { read_prefix(user_prefix[0], buf, len); }
PROP_HANDLER(PROP_USER_FILE_PREFIX_2)   { read_prefix(user_prefix[1], buf, len); }
PROP_HANDLER(PROP_SELECTED_FILE_PREFIX) { selected_prefix = buf[0]; }

char* get_file_prefix()
{
    static char sized[8];

    if (selected_prefix == 1 && user_prefix[0][0])
        return user_prefix[0];

    if (selected_prefix == 2 && user_prefix[1][0])
    {
        /* Saved files confirm L for full-size RAW (IMGLnnnn.CR2) and _ for
         * movies (IMG_nnnn.MOV). M and S are not checked with files. */
        int raw = pic_quality & 0x60000;
        int size = raw ? pic_quality & 0xF : (pic_quality >> 8) & 0xFF;
        char name[8];
        snprintf(name, sizeof(name), "%s%s", user_prefix[1],
                 is_movie_mode() ? "_" : size == 0 ? "L" : size == 1 ? "M" : "S");
        memcpy(sized, name, sizeof(sized));
        return sized;
    }

    return file_prefix;
}
#else
PROP_HANDLER(PROP_FILE_PREFIX)
{
    snprintf(file_prefix, sizeof(file_prefix), "%s", (const char *)buf);
    prop_handler_check = 1;
}

char* get_file_prefix()
{
    return file_prefix;
}
#endif

/* only one module (task, whatever) can set a custom prefix; all other requests will be denied */
/* returns a "key" with which you can restore the file prefix (so it won't get restored by mistake) */

int file_prefix_set(char* new_prefix)
{
    if (!prop_handler_check)
    {
        /* prop handler doesn't work; avoid flooding with requests */
        return 0;
    }

    /* too lazy to do a proper test and set (patch welcome) */
    int old_stat = cli();
    
    if (custom_file_prefix)
    {
        /* already set by someone else? */
        sei(old_stat);
        return 0;
    }

    custom_file_prefix = 1;
    sei(old_stat);

    /* save the old prefix, so we know what to restore */
    snprintf(old_prefix, sizeof(old_prefix), "%s", file_prefix);

    /* request the new prefix */
    char buf[8];
    memset(buf, 0, sizeof(buf));
    snprintf(buf, sizeof(buf), "%s", new_prefix);
    lens_wait_readytotakepic(64);
    int ok = prop_request_change_wait(PROP_FILE_PREFIX, buf, 8, 1000);
    
    /* did it work? */
    if (ok)
    {
        check_key = rand();
        return check_key + ~(*(int*)buf);
    }
    else
    {
        custom_file_prefix = 0;
        return 0;
    }
}

int file_prefix_reset(int key)
{
    if (custom_file_prefix)
    {
        int expected_key = check_key + ~(*(int*)file_prefix);
        if (key == expected_key)
        {
            lens_wait_readytotakepic(64);
            int ok = prop_request_change_wait(PROP_FILE_PREFIX, old_prefix, 8, 1000);
            if (ok)
            {
                custom_file_prefix = 0;
                return 1;
            }
        }
    }
    return 0;
}
