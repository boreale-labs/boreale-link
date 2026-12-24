// bl_console_id: the id made from the NAND, and which id wins.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <string.h>

#include "bl_console_id.h"
#include "sync_conf.h"
#include "check.h"

static const uint8_t AUTHOR_A[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
static const uint8_t AUTHOR_B[16] = { 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa6 };

static void test_derive(void)
{
    char id[BL_CONSOLE_ID_LEN + 1];
    CHECK(bl_console_id_derive(AUTHOR_A, id) && !strcmp(id, "1b9c9103"));
    CHECK(bl_console_id_derive(AUTHOR_B, id) && !strcmp(id, "b86b2900"));
    char again[BL_CONSOLE_ID_LEN + 1];
    CHECK(bl_console_id_derive(AUTHOR_B, again) && !strcmp(id, again));   // stable
}

static void test_unusable(void)
{
    uint8_t zero[16] = { 0 }, ff[16];
    memset(ff, 0xff, sizeof(ff));
    char id[BL_CONSOLE_ID_LEN + 1] = "junk";
    CHECK(!bl_console_author_usable(zero) && !bl_console_author_usable(ff) && !bl_console_author_usable(NULL));
    CHECK(!bl_console_id_derive(zero, id) && !id[0]);   // a failed read leaves zeros: never an id
    CHECK(bl_console_author_usable(AUTHOR_A));
}

static void test_resolve(void)
{
    BlConsoleId r;
    char nand[BL_CONSOLE_ID_LEN + 1];
    bl_console_id_derive(AUTHOR_A, nand);

    // A reinstall: nothing stored, the NAND still gives the same id.
    bl_console_id_resolve("", AUTHOR_A, &r);
    CHECK(r.source == BlConsoleIdSource_Nand && !strcmp(r.id, nand) && !r.former[0]);
    bl_console_id_resolve(NULL, AUTHOR_A, &r);
    CHECK(r.source == BlConsoleIdSource_Nand && !strcmp(r.id, nand) && !r.former[0]);

    // A console set up before: the stored random id becomes the former one.
    bl_console_id_resolve("5a0c3e11", AUTHOR_A, &r);
    CHECK(r.source == BlConsoleIdSource_Nand && !strcmp(r.id, nand) && !strcmp(r.former, "5a0c3e11"));

    // Already the NAND's: nothing to say.
    bl_console_id_resolve(nand, AUTHOR_A, &r);
    CHECK(r.source == BlConsoleIdSource_Nand && !strcmp(r.id, nand) && !r.former[0]);

    // A stored id that is not an id (upper case, short) is nobody's former id.
    bl_console_id_resolve("5A0C3E11", AUTHOR_A, &r);
    CHECK(r.source == BlConsoleIdSource_Nand && !r.former[0]);
    bl_console_id_resolve("5a0c", AUTHOR_A, &r);
    CHECK(!r.former[0]);

    // The author id could not be read (NULL) or is blank: the stored id stays.
    uint8_t zero[16] = { 0 };
    bl_console_id_resolve("5a0c3e11", NULL, &r);
    CHECK(r.source == BlConsoleIdSource_Stored && !strcmp(r.id, "5a0c3e11") && !r.former[0]);
    bl_console_id_resolve("5a0c3e11", zero, &r);
    CHECK(r.source == BlConsoleIdSource_Stored && !strcmp(r.id, "5a0c3e11"));

    // Nothing at all: no id yet.
    bl_console_id_resolve("", NULL, &r);
    CHECK(r.source == BlConsoleIdSource_None && !r.id[0] && !r.former[0]);

    CHECK(!strcmp(bl_console_id_source_name(BlConsoleIdSource_Nand), "nand") &&
          !strcmp(bl_console_id_source_name(BlConsoleIdSource_Stored), "stored") &&
          !strcmp(bl_console_id_source_name(BlConsoleIdSource_None), "none"));
}

// What decides whether the id is worth a line again after a reload.
static void test_same(void)
{
    BlConsoleId a, b;
    bl_console_id_resolve("deadbeef", AUTHOR_A, &a);
    bl_console_id_resolve("deadbeef", AUTHOR_A, &b);
    CHECK(bl_console_id_same(&a, &b));                      // a reload, nothing changed
    bl_console_id_resolve("cafecafe", AUTHOR_A, &b);
    CHECK(!bl_console_id_same(&a, &b));                     // another former id
    bl_console_id_resolve(a.id, AUTHOR_A, &b);
    CHECK(!bl_console_id_same(&a, &b));                     // link.conf agrees now: no former id
    bl_console_id_resolve(b.id, NULL, &a);
    CHECK(!strcmp(a.id, b.id) && !bl_console_id_same(&a, &b));   // the same id from another source
    const BlConsoleId none = { 0 };
    bl_console_id_resolve("", NULL, &a);
    CHECK(bl_console_id_same(&a, &none));
}

// The former id is published as a device id: an emuMMC's has its first digit flipped.
static void test_former_device_id(void)
{
    char d[SYNC_ID_LEN + 1];
    sync_conf_id_to_device("5a0c3e11", false, d);
    CHECK(!strcmp(d, "5a0c3e11"));
    sync_conf_id_to_device("5a0c3e11", true, d);
    CHECK(!strcmp(d, "da0c3e11"));
    sync_conf_id_to_device("da0c3e11", true, d);
    CHECK(!strcmp(d, "5a0c3e11"));
    sync_conf_id_to_device("", true, d);
    CHECK(!d[0]);
    sync_conf_id_to_device("zz", false, d);
    CHECK(!d[0]);
    SyncConf c;
    sync_conf_defaults(&c);
    memcpy(c.console_id, "5a0c3e11", 9);
    c.emummc = true;
    sync_conf_device_id(&c, d);
    CHECK(!strcmp(d, "da0c3e11"));
    CHECK(!c.former_console_id[0]);
}

int main(void)
{
    test_derive();
    test_unusable();
    test_resolve();
    test_same();
    test_former_device_id();
    return CHECK_DONE("console_id");
}
