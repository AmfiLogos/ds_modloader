/* Host unit test for combat_bugfixes.c filter_delegate + pred_defer_on_user.
 * Proves that when a MulticastDelegate has 2+ listeners, a matching deferred listener
 * is added to DeferredSlot ONCE (deferred_n == 1), not twice. */
#include "../modules/combat-bugfixes/combat_bugfixes.c"

typedef struct {
    void *klass;
    void *monitor;
    Obj target;
    Obj delegates;
} FakeDel;

typedef struct {
    void *klass;
    void *monitor;
    void *bounds;
    intptr_t max_length;
    Obj items[16];
} FakeArr;

typedef struct {
    void *klass;
    void *monitor;
    Obj owner;
} FakePassive;

static void *fake_obj_get_class(Obj o) { return o ? *(void **)o : NULL; }

static int combine_calls;
static Obj fake_combine(Obj a, Obj b, void *mi) {
    (void)mi;
    combine_calls++;
    return b ? b : a;
}

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void) {
    int cls_ck = 1, cls_other = 2, cls_del = 3, cls_arr = 4;
    int user_a = 10, user_b = 11, dmg1 = 20, dmg2 = 21, dmg3 = 22;

    I.object_get_class = fake_obj_get_class;
    O.del_target = (int32_t)offsetof(FakeDel, target);
    O.mcast_delegates = (int32_t)offsetof(FakeDel, delegates);
    O.passive_owner = (int32_t)offsetof(FakePassive, owner);
    M.del_combine_fn = (void *)fake_combine;
    M.del_combine_mi = NULL;

    FakePassive p_match1 = { &cls_ck, NULL, &user_a };
    FakePassive p_match2 = { &cls_ck, NULL, &user_a };
    FakePassive p_other_cls = { &cls_other, NULL, &user_a };
    FakePassive p_other_user = { &cls_ck, NULL, &user_b };

    FakeDel d_match1 = { &cls_del, NULL, &p_match1, NULL };
    FakeDel d_match2 = { &cls_del, NULL, &p_match2, NULL };
    FakeDel d_keep1  = { &cls_del, NULL, &p_other_cls, NULL };
    FakeDel d_keep2  = { &cls_del, NULL, &p_other_user, NULL };

    /* Case 1: single delegate (no invocation list array) */
    def_clear_for(&dmg1);
    DeferCtx ctx1 = { &cls_ck, &user_a, &dmg1 };
    Obj out1 = &d_match1; int dropped1 = 0;
    int sw1 = filter_delegate(&d_match1, pred_defer_on_user, &ctx1, &out1, &dropped1);
    DeferredSlot *s1 = def_find(&dmg1);
    CHECK(sw1 == 1 && out1 == NULL && dropped1 == 1);
    CHECK(s1 != NULL && s1->deferred_n == 1 && s1->deferred[0] == &d_match1);

    /* Case 2: 2 listeners (1 matching + 1 kept) -> must defer ONCE, NOT twice! */
    def_clear_for(&dmg2);
    FakeArr arr2 = { &cls_arr, NULL, NULL, 2, { &d_match1, &d_keep1 } };
    FakeDel mcast2 = { &cls_del, NULL, NULL, &arr2 };
    DeferCtx ctx2 = { &cls_ck, &user_a, &dmg2 };
    Obj out2 = &mcast2; int dropped2 = 0;
    int sw2 = filter_delegate(&mcast2, pred_defer_on_user, &ctx2, &out2, &dropped2);
    DeferredSlot *s2 = def_find(&dmg2);
    CHECK(sw2 == 1 && dropped2 == 1 && out2 == &d_keep1);
    CHECK(s2 != NULL && s2->deferred_n == 1 && s2->deferred[0] == &d_match1);
    printf("  case2 (2 listeners, 1 match): swapped=%d dropped=%d deferred_n=%d\n",
           sw2, dropped2, s2 ? s2->deferred_n : -1);

    /* Case 3: 4 listeners (2 matching + 2 kept) -> must defer EXACTLY 2 (one each), keep both */
    def_clear_for(&dmg3);
    combine_calls = 0;
    FakeArr arr3 = { &cls_arr, NULL, NULL, 4, { &d_keep1, &d_match1, &d_keep2, &d_match2 } };
    FakeDel mcast3 = { &cls_del, NULL, NULL, &arr3 };
    DeferCtx ctx3 = { &cls_ck, &user_a, &dmg3 };
    Obj out3 = &mcast3; int dropped3 = 0;
    int sw3 = filter_delegate(&mcast3, pred_defer_on_user, &ctx3, &out3, &dropped3);
    DeferredSlot *s3 = def_find(&dmg3);
    CHECK(sw3 == 1 && dropped3 == 2 && combine_calls == 1 && out3 == &d_keep2);
    CHECK(s3 != NULL && s3->deferred_n == 2 && s3->deferred[0] == &d_match1 && s3->deferred[1] == &d_match2);
    printf("  case3 (4 listeners, 2 match): swapped=%d dropped=%d deferred_n=%d\n",
           sw3, dropped3, s3 ? s3->deferred_n : -1);

    printf(fails ? "combat_bugfixes_test: %d FAIL\n" : "combat_bugfixes_test: all PASS\n", fails);
    return fails != 0;
}
