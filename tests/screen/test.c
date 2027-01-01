// The "time's up" screen left up with a bedtime (PlayGuard#867): a limit write
// that lifts the restriction turns today's bedtime off, waits, sets it again.
// The console is a model that answers as far as sync_exec asks.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <string.h>

#include "check.h"
#include "core/write_guard.h"
#include "sync_exec.h"

#define TODAY 2   // Tuesday

static struct {
    u16       days[7];
    PtBedtime bed[7];
    bool      unlocked, restricted, enabled;
    int       bed_writes, fail_bed_writes, waits, saves;
    uint32_t  waited_ms;
    bool      off_during_wait, locked_during_wait, recorded_during_wait, save_fails;
    SyncBedtime saved;
} M;

static SyncRecords rec;
static SyncBedtime bedtime;

// Of core/pure.c and sync_state.c.
bool pt_bedtime_ok(const PtBedtime *b) { return !b->on || (b->hour >= 16 && b->end_hour >= 5 && b->end_hour <= 9); }
bool pt_warns_only(const u16 c[PT_U16_COUNT]) { (void)c; return false; }
int  sync_played_today_min(const PtState *pt, int weekday) { (void)pt; (void)weekday; return 0; }

bool   core_read_only(void) { return false; }
Result core_change_allowed(void) { return 0; }

void pctl_play_timer_query(PtState *out)
{
    memset(out, 0, sizeof(*out));
    out->fw_supported = out->valid = true;
    out->enabled_valid = out->restricted_valid = out->temporary_unlocked_valid = out->bedtime_valid = true;
    out->enabled = M.enabled;
    out->restricted = M.restricted;
    out->temporary_unlocked = M.unlocked;
    memcpy(out->day_min, M.days, sizeof(M.days));
    memcpy(out->bed, M.bed, sizeof(M.bed));
    out->bedtime_enabled = M.bed[TODAY].on;
    out->bedtime_hour = M.bed[TODAY].hour;
    out->bedtime_minute = M.bed[TODAY].minute;
}

Result pctl_unlock_restriction_temporarily(void) { M.unlocked = true; return 0; }
Result pctl_relock(void) { M.unlocked = false; return 0; }
Result pctl_lock_state(u32 *pin_length, bool *unlocked)
{
    if (pin_length) *pin_length = 4;
    if (unlocked) *unlocked = M.unlocked;
    return 0;
}
Result pctl_play_timer_set_days(const u16 d[7])
{
    memcpy(M.days, d, sizeof(M.days));
    M.restricted = M.days[TODAY] == 0;
    M.enabled = false;
    return 0;
}
Result pctl_play_timer_set_bedtime(const PtBedtime bed[7], int today)
{
    (void)today;
    M.bed_writes++;
    if (M.fail_bed_writes && M.bed_writes >= M.fail_bed_writes) return 0xBAD;
    memcpy(M.bed, bed, sizeof(M.bed));
    return 0;
}
Result pctl_play_timer_start(void) { M.enabled = true; return 0; }
// Unused by these orders.
Result pctl_play_timer_set_alarm_disabled(bool d) { (void)d; return 0; }
Result pctl_play_timer_set_alarm_only(bool a) { (void)a; return 0; }
void   pctl_status_fetch(PctlStatus *out) { memset(out, 0, sizeof(*out)); }
Result pctl_set_safety_level(u32 level) { (void)level; return 0; }
Result pctl_set_stereo_vision_restricted(bool r) { (void)r; return 0; }
Result pctl_set_custom_settings(const PctlCustomSettings *s) { (void)s; return 0; }

static bool save_records(void *ctx, const SyncRecords *r)
{
    (void)ctx;
    (void)r;
    return true;
}

static bool save(void *ctx, const SyncBedtime *r)
{
    (void)ctx;
    if (M.save_fails) return false;
    M.saves++;
    M.saved = *r;
    return true;
}

static void wait_ms(void *ctx, uint32_t ms)
{
    (void)ctx;
    M.waits++;
    M.waited_ms = ms;
    M.off_during_wait = !M.bed[TODAY].on;
    M.locked_during_wait = !M.unlocked;
    M.recorded_during_wait = M.saved.off && M.saved.hour == 21 && M.saved.end_hour == 6;
}

// Today's time is over ("stop for today"), a bedtime at 21:00 every day.
static void reset(void)
{
    memset(&M, 0, sizeof(M));
    for (int d = 0; d < 7; d++) M.bed[d] = (PtBedtime){ true, 21, 0, 6, 0 };
    for (int d = 0; d < 7; d++) M.days[d] = 120;
    M.days[TODAY] = 0;
    M.restricted = M.enabled = true;
    sync_records_clear(&rec);
    sync_bedtime_parse(&bedtime, NULL, 0);
}

static SyncExecCtx context(int local_min)
{
    SyncExecCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.remote_timer_writes = true;
    ctx.weekday = TODAY;
    ctx.today = "2026-12-29";
    ctx.rec = &rec;
    ctx.save_records = save_records;
    ctx.bedtime = &bedtime;
    ctx.save_bedtime = save;
    ctx.wait_ms = wait_ms;
    ctx.local_min_ok = local_min >= 0;
    ctx.local_min = local_min;
    return ctx;
}

static SyncOutcome limit_today(const SyncExecCtx *ctx, uint16_t minutes)
{
    SyncIntent in;
    memset(&in, 0, sizeof(in));
    in.kind = SyncIntent_LimitToday;
    in.minutes = minutes;
    SyncOutcome out;
    sync_exec(&in, ctx, &out);
    return out;
}

static bool bedtime_as_before(void)
{
    const PtBedtime *b = &M.bed[TODAY];
    return b->on && b->hour == 21 && b->minute == 0 && b->end_hour == 6 && b->end_minute == 0;
}

static void test_closed(void)
{
    reset();
    const SyncExecCtx ctx = context(9 * 60 + 36);
    const SyncOutcome out = limit_today(&ctx, 120);
    CHECK(out.applied && !out.relock_failed);
    CHECK(M.waits == 1 && M.waited_ms == 5000 && M.off_during_wait && M.locked_during_wait && M.recorded_during_wait);
    CHECK(M.bed_writes == 2 && bedtime_as_before() && !M.unlocked && M.enabled);
    CHECK(!bedtime.off && !M.saved.off);
}

static void test_left_alone(void)
{
    static const int minutes[] = { 21 * 60 - 1, 22 * 60, 5 * 60, -1 };   // about to start, within, last night's, no clock
    for (size_t i = 0; i < sizeof(minutes) / sizeof(minutes[0]); i++) {
        reset();
        const SyncExecCtx ctx = context(minutes[i]);
        CHECK(limit_today(&ctx, 120).applied && M.bed_writes == 0 && bedtime_as_before());
    }
    // Still over: nothing lifted.
    reset();
    SyncExecCtx ctx = context(600);
    CHECK(limit_today(&ctx, 0).applied && M.bed_writes == 0);
    // Not restricted before: no screen to close.
    reset();
    M.days[TODAY] = 60;
    M.restricted = false;
    CHECK(limit_today(&ctx, 120).applied && M.bed_writes == 0);
    // No bedtime today.
    reset();
    M.bed[TODAY].on = false;
    CHECK(limit_today(&ctx, 120).applied && M.bed_writes == 0);
    // The record cannot be saved: the bedtime stays on.
    reset();
    M.save_fails = true;
    SyncOutcome out;
    sync_exec_close_screen(&ctx, &out);
    M.days[TODAY] = 120;
    M.restricted = false;
    sync_outcome_init(&out);
    sync_exec_close_screen(&ctx, &out);
    CHECK(M.bed_writes == 0 && !bedtime.off);
}

static SyncOutcome order(const SyncExecCtx *ctx, SyncIntentKind kind, uint16_t minutes)
{
    SyncIntent in;
    memset(&in, 0, sizeof(in));
    in.kind = kind;
    in.minutes = minutes;
    SyncOutcome out;
    sync_exec(&in, ctx, &out);
    return out;
}

// Parental controls unlocked for now: the console says its timer is off. More
// time is given first, then the lock: the timer runs again on the new limit.
static void test_extra_while_unlocked(void)
{
    const SyncExecCtx ctx = context(600);
    reset();
    M.days[TODAY] = 180;
    M.restricted = M.enabled = false;
    M.unlocked = true;
    SyncOutcome out = order(&ctx, SyncIntent_BonusTime, 30);
    CHECK(out.applied && out.reason == SyncReason_None && !out.did_unlock);
    CHECK(M.days[TODAY] == 210 && rec.extra_base == 180 && rec.extra_value == 210);
    CHECK(M.unlocked && !rec.relock_pending);   // the parent's unlock is left as it is
    out = order(&ctx, SyncIntent_LockNow, 0);
    CHECK(out.applied && !M.unlocked && M.enabled && M.days[TODAY] == 210);
    // No limit today, unlocked or not; the timer off and locked.
    reset();
    M.days[TODAY] = PT_DAY_NOLIMIT;
    M.restricted = M.enabled = false;
    M.unlocked = true;
    CHECK(order(&ctx, SyncIntent_BonusTime, 30).reason == SyncReason_NoLimitToday);
    M.days[TODAY] = 180;
    M.unlocked = false;
    CHECK(order(&ctx, SyncIntent_BonusTime, 30).reason == SyncReason_NoLimitToday && M.days[TODAY] == 180);
}

// A host that cannot block: off now, set again later.
static void test_in_two_halves(void)
{
    reset();
    M.restricted = false;
    SyncExecCtx ctx = context(600);
    ctx.wait_ms = NULL;
    SyncOutcome out;
    sync_outcome_init(&out);
    CHECK(sync_exec_bedtime_off(&ctx, &out) && !out.relock_failed);
    CHECK(!M.bed[TODAY].on && M.saved.off && bedtime.off && M.waits == 0 && !M.unlocked);
    CHECK(sync_exec_restore_bedtime(&ctx, &out) && bedtime_as_before() && !M.saved.off && M.bed_writes == 2);
    // Nothing to turn off within the bedtime's hours.
    ctx.local_min = 22 * 60;
    CHECK(!sync_exec_bedtime_off(&ctx, &out) && M.bed_writes == 2);
}

// The second write does not go through, then the process stops.
static void test_set_again_later(void)
{
    reset();
    M.fail_bed_writes = 2;
    const SyncExecCtx ctx = context(600);
    CHECK(limit_today(&ctx, 120).applied);
    CHECK(!M.bed[TODAY].on && bedtime.off && M.saved.off && !M.unlocked);

    char text[256];
    const size_t n = sync_bedtime_write(&M.saved, text, sizeof(text));
    CHECK(n && strstr(text, "bedtime=2,21,0,6,0\n"));
    sync_bedtime_parse(&bedtime, text, n);   // as read at the next start
    CHECK(bedtime.off && bedtime.weekday == 2 && bedtime.hour == 21 && bedtime.end_hour == 6);

    SyncOutcome out;
    CHECK(!sync_exec_restore_bedtime(&ctx, &out) && bedtime.off && out.rc == 0xBAD);
    M.fail_bed_writes = 0;
    M.unlocked = true;   // stopped between an unlock and its lock
    rec.relock_pending = true;
    CHECK(sync_exec_restore_bedtime(&ctx, &out) && !bedtime.off && !rec.relock_pending);
    CHECK(bedtime_as_before() && !M.unlocked);
}

// A bedtime set since is the parent's: kept.
static void test_newer_bedtime_kept(void)
{
    reset();
    const SyncExecCtx ctx = context(600);
    bedtime.off = true;
    bedtime.weekday = TODAY;
    bedtime.hour = 20;
    SyncOutcome out;
    CHECK(sync_exec_restore_bedtime(&ctx, &out) && !bedtime.off && M.bed_writes == 0 && M.bed[TODAY].hour == 21);
}

// The file: absent, unknown keys kept, a newer schema left alone.
static void test_file(void)
{
    SyncBedtime b;
    char out[256];
    sync_bedtime_parse(&b, "", 0);
    CHECK(!b.off && sync_bedtime_write(&b, out, sizeof(out)) && !strcmp(out, "schema=1\n"));
    const char *unknown = "schema=1\nlater=7\nbedtime=1,20,30,7,0\n";
    sync_bedtime_parse(&b, unknown, strlen(unknown));
    CHECK(b.off && b.minute == 30);
    b.off = false;
    CHECK(sync_bedtime_write(&b, out, sizeof(out)) && strstr(out, "later=7") && !strstr(out, "bedtime="));
    const char *newer = "schema=2\nbedtime=1,20,30,7,0\n";
    sync_bedtime_parse(&b, newer, strlen(newer));
    CHECK(!b.off && !sync_bedtime_write(&b, out, sizeof(out)));
    const char *broken = "schema=1\nbedtime=9,20,30\n";
    sync_bedtime_parse(&b, broken, strlen(broken));
    CHECK(!b.off);
}

int main(void)
{
    test_closed();
    test_left_alone();
    test_extra_while_unlocked();
    test_in_two_halves();
    test_set_again_later();
    test_newer_bedtime_kept();
    test_file();
    CHECK_DONE("screen: the time's up screen with a bedtime");
}
