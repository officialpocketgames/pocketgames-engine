// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 89: the per-process ledger of winemetal's unix side
// (dxmt/src/winemetal/unix/winemetal_proc_objects.h), with fake objects whose reference counts
// the test keeps:
//   - two processes' objects; ending one releases exactly its own, newest first, only after its
//     committed work completed; the other's stay; a repeated end is harmless;
//   - the end waits for work in flight, and gives up after the timeout;
//   - the normal path: a released object is never released again at the end; an object both
//     processes hold (the device) keeps the other's references;
//   - the floor: never below the tables' own references (extra_own for spec 06's 32-bit table);
//   - views go to release_view once per create; a view released normally doesn't;
//   - a PEB address reused by a later process starts afresh; the table grows past its first size;
//   - (the build 111 crash) a view's release from a thread of no pseudo-process (a program's end):
//     with one create, that release and then the end hook give exactly one app release, made on
//     the main queue; build 111's counting, replayed, gave two and freed the shared layer; two
//     holders: the debt and its payment, its cap; untracked calls; a program's own release.
// Only the device shows that ntdll calls the hook at a force quit, and the memory coming back
// (TESTS.md device check 43).

#define _GNU_SOURCE
#include "winemetal_proc_objects.h"

#include <stdio.h>
#include <time.h>
#include <unistd.h>

static int g_checks, g_failures;
#define CHECK(cond)                                                                                                    \
  do {                                                                                                                 \
    g_checks++;                                                                                                        \
    if (!(cond)) {                                                                                                     \
      g_failures++;                                                                                                    \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                           \
    }                                                                                                                  \
  } while (0)

/* ---- fake objects: object n (1..kObjects) has refs[n] references ---- */

#define kObjects 4096
static uint64_t refs[kObjects + 1];
static int over_released;
/* the order of releases that freed an object, and of view releases */
static uint64_t freed[kObjects + 1];
static unsigned freed_n;
static uint64_t views_released[16];
static unsigned views_n;
static _Atomic int completed_flag;
static _Atomic int release_before_completion;

static void
fake_retain(uint64_t o) {
  refs[o]++;
}

static void
fake_release(uint64_t o) {
  if (!completed_flag)
    release_before_completion = 1;
  if (refs[o] == 0) {
    over_released++;
    return;
  }
  if (--refs[o] == 0)
    freed[freed_n++] = o;
}

static uint64_t
fake_retain_count(uint64_t o) {
  return refs[o];
}

static void
fake_release_view(uint64_t v) {
  views_released[views_n++] = v;
}

static const struct wmp_ops ops = {fake_retain, fake_release, fake_retain_count, fake_release_view};

static void
reset(void) {
  memset(refs, 0, sizeof(refs));
  memset(freed, 0, sizeof(freed));
  freed_n = views_n = 0;
  over_released = 0;
  completed_flag = 1;
  release_before_completion = 0;
}

/* the program creates object o (+1 handed to it) */
static void
create(struct wmp_state *s, uint64_t o, uint64_t owner) {
  refs[o]++;
  wmp_add_ref(s, o, owner, WMP_OBJECT, 0);
}

/* the program releases object o, as dxmt_ios_proc_release does */
static void
program_release(struct wmp_state *s, uint64_t o, uint64_t owner) {
  enum wmp_release_result r = wmp_release_ref(s, o, owner);
  fake_release(o);
  if (r == WMP_LAST)
    fake_release(o);
}

static void
end_process(struct wmp_state *s, uint64_t owner, uint64_t timeout_ns, struct wmp_end *end) {
  wmp_take_ended(s, owner, timeout_ns, end);
  wmp_give_back(&ops, end->records, end->count);
}

static const uint64_t A = 0x7f0000001000ull, B = 0x7f0000009000ull;

static void
test_two_processes(void) {
  reset();
  struct wmp_state s = WMP_STATE_INIT(&ops);
  /* A: a queue (1), buffers 2 and 3, a texture 4 retained twice more; B: 10, 11 */
  create(&s, 1, A);
  create(&s, 10, B);
  create(&s, 2, A);
  create(&s, 3, A);
  create(&s, 11, B);
  create(&s, 4, A);
  fake_retain(4);
  wmp_add_ref(&s, 4, A, WMP_OBJECT, 0);
  fake_retain(4);
  wmp_add_ref(&s, 4, A, WMP_OBJECT, 0);
  CHECK(refs[4] == 4); /* the program's 3 and the record's own */
  program_release(&s, 3, A); /* released normally: gone at once */
  CHECK(refs[3] == 0 && freed_n == 1 && freed[0] == 3);

  struct wmp_end end;
  end_process(&s, A, 1000000, &end);
  CHECK(end.known && end.drained && end.count == 3);
  /* newest first: 4, 2, 1; nothing of B; 3 not again */
  CHECK(freed_n == 4 && freed[1] == 4 && freed[2] == 2 && freed[3] == 1);
  CHECK(refs[1] == 0 && refs[2] == 0 && refs[4] == 0);
  CHECK(refs[10] == 2 && refs[11] == 2);
  CHECK(over_released == 0);
  free(end.records);

  /* a repeated end of A finds nothing */
  end_process(&s, A, 1000000, &end);
  CHECK(!end.known && end.count == 0 && freed_n == 4);
  free(end.records);

  /* B goes on: its objects work normally, and its end takes the rest */
  program_release(&s, 10, B);
  CHECK(refs[10] == 0);
  end_process(&s, B, 1000000, &end);
  CHECK(end.count == 1 && refs[11] == 0 && over_released == 0);
  free(end.records);
  free(s.slots);
}

static void
test_shared_device(void) {
  reset();
  struct wmp_state s = WMP_STATE_INIT(&ops);
  /* the device (1) is one object; the app holds 1, A retains it twice, B once */
  refs[1] = 1;
  fake_retain(1);
  wmp_add_ref(&s, 1, A, WMP_OBJECT, 0);
  fake_retain(1);
  wmp_add_ref(&s, 1, A, WMP_OBJECT, 0);
  fake_retain(1);
  wmp_add_ref(&s, 1, B, WMP_OBJECT, 0);
  CHECK(refs[1] == 1 + 2 + 1 + 2); /* app, A's two, B's one, two records' own */
  struct wmp_end end;
  end_process(&s, A, 1000000, &end);
  CHECK(refs[1] == 1 + 1 + 1); /* A's two and its record's own gone */
  free(end.records);
  program_release(&s, 1, B);
  CHECK(refs[1] == 1 && over_released == 0);
  free(s.slots);
}

struct completer {
  struct wmp_state *s;
  struct wmp_proc *p;
  unsigned delay_ms;
};

static void *
complete_later(void *arg) {
  struct completer *c = arg;
  usleep(c->delay_ms * 1000);
  completed_flag = 1;
  wmp_completed(c->s, c->p);
  return NULL;
}

static uint64_t
now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void
test_waits_for_work(void) {
  reset();
  struct wmp_state s = WMP_STATE_INIT(&ops);
  create(&s, 1, A);
  create(&s, 2, A);
  CHECK(wmp_will_commit(&s, B) == NULL); /* B has nothing recorded */
  struct wmp_proc *p = wmp_will_commit(&s, A);
  CHECK(p != NULL && p->inflight == 1);
  completed_flag = 0;
  struct completer c = {&s, p, 100};
  pthread_t thread;
  pthread_create(&thread, NULL, complete_later, &c);
  uint64_t t0 = now_ns();
  struct wmp_end end;
  end_process(&s, A, 2000000000ull, &end);
  uint64_t waited = now_ns() - t0;
  pthread_join(thread, NULL);
  CHECK(end.drained && end.count == 2);
  CHECK(!release_before_completion); /* nothing released while its work was in flight */
  CHECK(waited >= 90000000ull && waited < 1500000000ull);
  CHECK(refs[1] == 0 && refs[2] == 0);
  free(end.records);

  /* work that never completes: the end gives up after the timeout and releases anyway */
  reset();
  create(&s, 5, B);
  struct wmp_proc *q = wmp_will_commit(&s, B);
  CHECK(q != NULL);
  t0 = now_ns();
  end_process(&s, B, 150000000ull, &end);
  waited = now_ns() - t0;
  CHECK(!end.drained && end.left_inflight == 1 && end.count == 1);
  CHECK(waited >= 140000000ull && waited < 1500000000ull);
  CHECK(refs[5] == 0);
  free(end.records);
  /* the late completion only drops its own reference to the ended process */
  wmp_completed(&s, q);
  CHECK(s.procs == NULL);
  free(s.slots);
}

static void
test_floor(void) {
  reset();
  struct wmp_state s = WMP_STATE_INIT(&ops);
  /* a 32-bit texture: the program's 1, this record's own, the 32-bit table's own */
  create(&s, 7, A);
  refs[7]++; /* the 32-bit table's own */
  /* an inflated count (a retain the program never had) can't take the other table's reference */
  wmp_add_ref(&s, 7, A, WMP_OBJECT, 0);
  struct wmp_end end;
  wmp_take_ended(&s, A, 1000000, &end);
  CHECK(end.count == 1);
  end.records[0].extra_own = 1;
  wmp_give_back(&ops, end.records, end.count);
  CHECK(refs[7] == 1); /* only the 32-bit table's own left; the caller gives it back */
  fake_release(7);
  CHECK(refs[7] == 0 && over_released == 0);
  free(end.records);
  free(s.slots);
}

static void
test_views(void) {
  reset();
  struct wmp_state s = WMP_STATE_INIT(&ops);
  wmp_add_ref(&s, 100, A, WMP_VIEW, 0);
  wmp_add_ref(&s, 101, A, WMP_VIEW, 0);
  CHECK(refs[100] == 0); /* a view holds no reference */
  CHECK(wmp_release_ref(&s, 101, A) == WMP_LAST_VIEW); /* released normally */
  CHECK(wmp_release_ref(&s, 101, A) == WMP_UNCOUNTED);
  struct wmp_end end;
  end_process(&s, A, 1000000, &end);
  CHECK(views_n == 1 && views_released[0] == 100);
  CHECK(over_released == 0);
  free(end.records);
  free(s.slots);
}

/* ---- spec 05, the build 111 crash: a view's release from any thread ----
   The app's "view" is a retain on its one shared game layer (L): the game view holds one
   reference of its own, each create adds one, and the app's release (a plain release) takes one
   back. The ledger's release_view is wired, in the app, to a post onto the main queue; here it
   posts onto a fake main queue that only the test's main thread drains. */

static const uint64_t L = 0x7f00000a0000ull; /* the shared game layer */
static uint64_t layer_refs;
static int layer_freed;      /* its last reference went while the game view still had it */
static int layer_over;       /* released below zero */
static unsigned app_releases;
static pthread_t g_main_thread;
static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t main_queue[64];
static unsigned queue_n, posted_off_main, released_off_main;

static void
app_create_view(void) {
  layer_refs++; /* the app's create retains the shared layer */
}

static void
app_release_view(uint64_t v) {
  if (!pthread_equal(pthread_self(), g_main_thread))
    released_off_main++;
  app_releases++;
  if (v != L || layer_refs == 0) {
    layer_over++;
    return;
  }
  if (--layer_refs == 0)
    layer_freed = 1;
}

/* what dxmt_ios_release_metal_view_on_main does: dispatch_async to the main queue */
static void
post_release_view(uint64_t v) {
  pthread_mutex_lock(&queue_lock);
  if (!pthread_equal(pthread_self(), g_main_thread))
    posted_off_main++;
  main_queue[queue_n++] = v;
  pthread_mutex_unlock(&queue_lock);
}

static void
drain_main_queue(void) {
  pthread_mutex_lock(&queue_lock);
  uint64_t queued[64];
  unsigned n = queue_n;
  memcpy(queued, main_queue, sizeof(queued));
  queue_n = 0;
  pthread_mutex_unlock(&queue_lock);
  for (unsigned i = 0; i < n; i++)
    app_release_view(queued[i]);
}

static const struct wmp_ops main_ops = {fake_retain, fake_release, fake_retain_count, post_release_view};

static void
reset_layer(void) {
  layer_refs = 1; /* the game view's own */
  layer_freed = layer_over = 0;
  app_releases = posted_off_main = released_off_main = 0;
  queue_n = 0;
}

/* a program's create: the app retains the layer, the ledger counts it (dxmt_ios_proc_view_created) */
static void
program_creates_view(struct wmp_state *s, uint64_t owner) {
  app_create_view();
  wmp_add_ref(s, L, owner, WMP_VIEW, 0);
}

/* ntdll's last exiting thread: no TEB any more (ios_current_peb() is NULL), then spec 35's end
   releases the drawable's view, then DXMT's end hook runs (ios_exit.c's order) */
struct ending {
  struct wmp_state *s;
  uint64_t owner;
  enum wmp_view_caller pgl_caller; /* as dxmt_ios_view_release decides; PROGRAM with owner 0 is
                                      how build 111 counted it */
  enum wmp_release_result pgl_result;
  uint32_t end_views;
};

static void *
ending_thread(void *arg) {
  struct ending *e = arg;
  e->pgl_result = wmp_view_release(e->s, L, 0, e->pgl_caller);
  struct wmp_end end;
  wmp_take_ended(e->s, e->owner, 1000000, &end);
  for (uint32_t i = 0; i < end.count; i++)
    if (end.records[i].kind == WMP_VIEW)
      e->end_views += (uint32_t)end.records[i].count; /* the "and <n> views" of the line */
  wmp_give_back(&main_ops, end.records, end.count);
  free(end.records);
  return NULL;
}

static void
end_on_ending_thread(struct ending *e) {
  pthread_t thread;
  pthread_create(&thread, NULL, ending_thread, e);
  pthread_join(thread, NULL);
}

static void
test_view_release_from_ending_thread(void) {
  g_main_thread = pthread_self();

  /* build 111 as it was: the end thread's release counted nothing (no owner), so the end
     released the view again; the second program's end freed the shared layer */
  reset_layer();
  struct wmp_state old = WMP_STATE_INIT(&main_ops);
  for (int run = 0; run < 2; run++) {
    program_creates_view(&old, A);
    struct ending e = {&old, A, WMP_CALLER_PROGRAM, WMP_UNCOUNTED, 0};
    end_on_ending_thread(&e);
    CHECK(e.pgl_result == WMP_UNCOUNTED && e.end_views == 1); /* "… and 1 views" */
    drain_main_queue();
  }
  CHECK(app_releases == 4 && layer_freed); /* two creates, four releases: the layer went */
  free(old.slots);

  /* now: one create, its release from the ending thread (no pseudo-process), then the end hook:
     exactly one app release, made on the main queue; the layer keeps the game view's reference */
  reset_layer();
  struct wmp_state s = WMP_STATE_INIT(&main_ops);
  for (int run = 0; run < 3; run++) { /* the same program again and again in one app run */
    program_creates_view(&s, A);
    CHECK(layer_refs == 2);
    struct ending e = {&s, A, WMP_CALLER_NO_PROCESS, WMP_UNCOUNTED, 0};
    end_on_ending_thread(&e);
    CHECK(e.pgl_result == WMP_LAST_VIEW);
    CHECK(e.end_views == 0); /* "… and 0 views": nothing left for the end */
    CHECK(app_releases == (unsigned)run && queue_n == 1); /* posted, not yet made */
    drain_main_queue();
    CHECK(app_releases == (unsigned)run + 1 && layer_refs == 1);
  }
  CHECK(posted_off_main == 3 && released_off_main == 0 && !layer_freed && layer_over == 0);
  CHECK(s.used == 0);

  /* a program whose release comes from its own thread: one release, on the main queue too */
  reset_layer();
  program_creates_view(&s, B);
  CHECK(wmp_view_release(&s, L, B, WMP_CALLER_PROGRAM) == WMP_LAST_VIEW);
  CHECK(app_releases == 0 && queue_n == 1);
  struct wmp_end b_end;
  wmp_take_ended(&s, B, 1000000, &b_end);
  CHECK(b_end.count == 0); /* its end finds nothing */
  free(b_end.records);
  drain_main_queue();
  CHECK(app_releases == 1 && layer_refs == 1 && released_off_main == 0);

  /* a program that ends without releasing at all: its end releases once per create */
  reset_layer();
  program_creates_view(&s, A);
  program_creates_view(&s, A); /* two swap chains' views: one record, count 2 */
  struct wmp_end end;
  wmp_take_ended(&s, A, 1000000, &end);
  CHECK(end.count == 1 && end.records[0].count == 2);
  wmp_give_back(&main_ops, end.records, end.count);
  free(end.records);
  drain_main_queue();
  CHECK(app_releases == 2 && layer_refs == 1 && !layer_freed);

  /* two processes hold the view; a release from no pseudo-process is owed, and paid by the first
     holder to end (it releases nothing); the other's own release is its one */
  reset_layer();
  program_creates_view(&s, A);
  program_creates_view(&s, B);
  CHECK(layer_refs == 3);
  struct ending a = {&s, A, WMP_CALLER_NO_PROCESS, WMP_UNCOUNTED, 0};
  end_on_ending_thread(&a);
  CHECK(a.pgl_result == WMP_DEBT && a.end_views == 0);
  CHECK(wmp_find(&s, L, WMP_OWNER_DEBT) < 0); /* paid at A's end */
  CHECK(wmp_view_release(&s, L, B, WMP_CALLER_PROGRAM) == WMP_LAST_VIEW);
  drain_main_queue();
  CHECK(app_releases == 2 && layer_refs == 1 && !layer_freed && s.used == 0);

  /* the debt never grows past what the holders hold */
  reset_layer();
  program_creates_view(&s, A);
  program_creates_view(&s, B);
  CHECK(wmp_view_release(&s, L, 0, WMP_CALLER_NO_PROCESS) == WMP_DEBT);
  CHECK(wmp_view_release(&s, L, 0, WMP_CALLER_NO_PROCESS) == WMP_DEBT);
  CHECK(wmp_view_release(&s, L, 0, WMP_CALLER_NO_PROCESS) == WMP_UNCOUNTED); /* owed 2 of 2 */
  long debt = wmp_find(&s, L, WMP_OWNER_DEBT);
  CHECK(debt >= 0 && s.slots[debt].count == 2);
  struct wmp_end end_a, end_b;
  wmp_take_ended(&s, A, 1000000, &end_a);
  wmp_take_ended(&s, B, 1000000, &end_b);
  CHECK(end_a.count == 1 && end_a.records[0].count == 0 && end_b.count == 1 && end_b.records[0].count == 0);
  CHECK(s.used == 0);
  free(end_a.records);
  free(end_b.records);
  drain_main_queue();
  queue_n = 0;

  /* untracked calls (spec 33's frontend) neither count nor uncount, but still release; a null
     view does nothing */
  reset_layer();
  program_creates_view(&s, A);
  CHECK(wmp_view_release(&s, L, A, WMP_CALLER_UNTRACKED) == WMP_UNCOUNTED);
  CHECK(wmp_find(&s, L, A) >= 0 && queue_n == 1);
  CHECK(wmp_view_release(&s, 0, A, WMP_CALLER_PROGRAM) == WMP_UNCOUNTED && queue_n == 1);
  CHECK(wmp_view_release(&s, 0, 0, WMP_CALLER_NO_PROCESS) == WMP_UNCOUNTED && queue_n == 1);
  wmp_take_ended(&s, A, 1000000, &end);
  CHECK(end.count == 1 && end.records[0].count == 1);
  free(end.records);
  queue_n = 0;
  free(s.slots);
}

static void
test_reuse_and_growth(void) {
  reset();
  struct wmp_state s = WMP_STATE_INIT(&ops);
  for (uint64_t o = 1; o <= 3000; o++)
    create(&s, o, A);
  CHECK(s.capacity >= 4096 && s.used == 3000);
  for (uint64_t o = 1; o <= 3000; o += 2)
    program_release(&s, o, A);
  struct wmp_end end;
  end_process(&s, A, 1000000, &end);
  CHECK(end.count == 1500);
  bool all_freed = true, newest_first = true;
  for (uint64_t o = 1; o <= 3000; o++)
    all_freed &= refs[o] == 0;
  for (uint32_t i = 1; i < end.count; i++)
    newest_first &= end.records[i - 1].seq > end.records[i].seq;
  CHECK(all_freed && newest_first && s.used == 0 && over_released == 0);
  free(end.records);
  /* a later process whose PEB lands at A's address starts afresh */
  create(&s, 3001, A);
  end_process(&s, A, 1000000, &end);
  CHECK(end.known && end.count == 1 && refs[3001] == 0);
  free(end.records);
  free(s.slots);
}

static void
test_ignored(void) {
  reset();
  struct wmp_state s = WMP_STATE_INIT(&ops);
  CHECK(wmp_add_ref(&s, 0, A, WMP_OBJECT, 0) == WMP_NOT_ADDED); /* a null object */
  CHECK(wmp_add_ref(&s, 1, 0, WMP_OBJECT, 0) == WMP_NOT_ADDED); /* no pseudo-process */
  CHECK(refs[1] == 0 && s.used == 0);
  CHECK(wmp_release_ref(&s, 1, A) == WMP_UNCOUNTED);
  struct wmp_end end;
  end_process(&s, A, 1000000, &end); /* an owner never seen */
  CHECK(!end.known && end.count == 0);
  free(end.records);
  free(s.slots);
}

int
main(void) {
  test_two_processes();
  test_shared_device();
  test_waits_for_work();
  test_floor();
  test_views();
  test_view_release_from_ending_thread();
  test_reuse_and_growth();
  test_ignored();
  printf("test_proc_objects: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
