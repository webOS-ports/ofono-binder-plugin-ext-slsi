/*
 * oFono binder plugin extension for Samsung SLSI (Shannon) modems
 *
 * Copyright (C) 2026 Herman van Hazendonk <github.com@herrie.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 */

#define _GNU_SOURCE /* memmem */
#include "slsi_ims_msg.h"

#include "test_ims_msg_expected.h"

#include <string.h>

#define assert_bytes(b, data, len) \
    test_assert_bytes(b, data, len, G_STRLOC)

static
void
test_assert_bytes(
    GBytes* b,
    const void* data,
    gsize len,
    const char* loc)
{
    gsize size;
    const guint8* ptr = g_bytes_get_data(b, &size);

    if (size != len || memcmp(ptr, data, len)) {
        gsize i;

        for (i = 0; i < MIN(size, len) && ptr[i] == ((guint8*)data)[i]; i++);
        g_error("%s: %u bytes, expected %u; first difference at %u", loc,
            (guint)size, (guint)len, (guint)i);
    }
    g_bytes_unref(b);
}

static
void
test_stack(
    void)
{
    static const guint8 start0[] = { 1, 1 };
    static const guint8 stop1[] = { 0, 2 };

    assert_bytes(slsi_ims_msg_stack(TRUE, 0), start0, sizeof(start0));
    assert_bytes(slsi_ims_msg_stack(FALSE, 1), stop1, sizeof(stop1));
}

static
void
test_menu_minimal(
    void)
{
    SlsiImsConfig config;

    memset(&config, 0, sizeof(config));
    config.manufacturer = "Google";
    config.model = "Pixel 6a";
    config.product = "LuneOS";
    config.os_version = "Linux";
    config.user_agent = "Google Pixel 6a / LuneOS";
    assert_bytes(slsi_ims_msg_hidden_menu(&config), expected_menu,
        sizeof(expected_menu));
}

static
void
test_menu_minimal_empty(
    void)
{
    SlsiImsConfig config;
    GBytes* b;
    gsize len;
    const guint8* d;

    /* Only the five timers */
    memset(&config, 0, sizeof(config));
    b = slsi_ims_msg_hidden_menu(&config);
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,3 + 5 * 6);
    g_assert_cmpuint(d[0], == ,0);
    g_assert_cmpuint(d[1] | (d[2] << 8), == ,5 * 6);
    g_assert_cmpuint(d[3] | (d[4] << 8), == ,523);
    g_assert_cmpuint(d[5], == ,30);
    g_bytes_unref(b);
}

static
void
test_throttled(
    void)
{
    /* 0x1_0000_ea60 ms, the IMS APN and one more, cid 5 */
    static const guint8 ind[] = {
        0x60, 0xea, 0x00, 0x00,  0x01, 0x00, 0x00, 0x00,
        0x41, 0x00, 0x00, 0x00,  0x05, 0x00, 0x00, 0x00,  0x77
    };
    guint64 ms = 0;
    guint apn = 0, cid = 0;

    g_assert(slsi_ims_msg_parse_throttled_ind(ind, sizeof(ind), &ms, &apn,
        &cid));
    g_assert(ms == G_GUINT64_CONSTANT(0x10000ea60));
    g_assert_cmpuint(apn, == ,0x41);
    g_assert(apn & SLSI_APN_TYPE_IMS);
    g_assert_cmpuint(cid, == ,5);
    g_assert(slsi_ims_msg_parse_throttled_ind(ind, 16, &ms, &apn, &cid));
    g_assert(!slsi_ims_msg_parse_throttled_ind(ind, 15, &ms, &apn, &cid));
    g_assert(!slsi_ims_msg_parse_throttled_ind(ind, 0, &ms, &apn, &cid));
}

static
void
test_menu_stock(
    void)
{
    static const guint8 head[] = {
        0x00, 0x00, 0x00,                   /* length, checked below */
        0x07, 0x00, 'I', 'M', 'S', '#', '#',
        0x09, 0x00, 0xc4, 0x13, 0x00, 0x00, /* 5060 */
        0x0a, 0x00, 0xc4, 0x13, 0x00, 0x00,
        0x0b, 0x00, 0xc0, 0x27, 0x09, 0x00, /* 600000 */
        0x08, 0x01, 0x62, 0x1b, 0x00, 0x00, /* 264: 7010 */
        0x0a, 0x01, 0xbc, 0x66, 0x00, 0x00, /* 266: 26300 */
        0x0b, 0x02, 0x1e, 0x00, 0x00, 0x00  /* 523: 30 */
    };
    static const guint8 model[] = {
        0x05, 0x03, 'P', 'i', 'x', 'e', 'l', '6', 'a', '#', '#'
    };
    static const guint8 tail[] = {
        0x07, 0x02, 'G', ' ', 'P', '#', '#',    /* 519 as it is */
        0x14, 0x04, 0x01, 0x00, 0x00, 0x00,     /* 1044: 1 */
        0x15, 0x04, 0x00, 0x00, 0x00, 0x00,     /* 1045: 0 */
        0x38, 0x04, 0x00, 0x00, 0x00, 0x00,     /* 1080: 0 */
        0x39, 0x04, 0x00, 0x00, 0x00, 0x00,     /* 1081: 0 */
        0x3a, 0x04, 0x00, 0x00, 0x00, 0x00,     /* 1082: 0 */
        0x3c, 0x04, 0x00, 0x00, 0x00, 0x00      /* 1084: 0 */
    };
    SlsiImsConfig config;
    GBytes* b;
    gsize len;
    const guint8* d;

    memset(&config, 0, sizeof(config));
    config.stock_menu = TRUE;
    config.model = "Pixel 6a";  /* sanitized: no space */
    config.user_agent = "G P";  /* not sanitized */
    b = slsi_ims_msg_hidden_menu(&config);
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(d[1] | (d[2] << 8), == ,len - 3);
    g_assert(!memcmp(d + 3, head + 3, sizeof(head) - 3));
    g_assert(memmem(d, len, model, sizeof(model)));
    g_assert_cmpuint(len, >= ,sizeof(tail));
    g_assert(!memcmp(d + len - sizeof(tail), tail, sizeof(tail)));
    g_bytes_unref(b);
}

static
void
test_oma_dm(
    void)
{
    assert_bytes(slsi_ims_msg_oma_dm(), expected_oma_dm,
        sizeof(expected_oma_dm));
}

static
void
test_add_pdn_dual(
    void)
{
    static const char* addr[] = { "10.20.30.40/24",
        "2607:fb90:1:2::3/64", NULL };
    static const char* dns[] = { "8.8.8.8", "2001:4860:4860::8888",
        "8.8.4.4", "2001:4860:4860::8844", "1.1.1.1", NULL };
    static const char* pcscf[] = { "10.1.1.1", "fd00:976a::9",
        "fd00:976a::10", NULL };
    SlsiPdnInfo pdn;

    g_assert(slsi_ims_pdn_info_parse(&pdn, addr, dns, pcscf));
    g_assert_cmpuint(pdn.ip_type, == ,SLSI_IP_V4 | SLSI_IP_V6);
    assert_bytes(slsi_ims_msg_add_pdn_info(&pdn, SLSI_ADD_PDN_INITIAL, 0x23),
        expected_pdn_dual, sizeof(expected_pdn_dual));
}

static
void
test_add_pdn_v6(
    void)
{
    /* A v4 P-CSCF without a v4 address isn't sent */
    static const char* addr[] = { "bogus", "2607:fb90:1:2::3", NULL };
    static const char* dns[] = { "2001:4860:4860::8888", NULL };
    static const char* pcscf[] = { "10.1.1.1", " fd00:976a::9 ", NULL };
    SlsiPdnInfo pdn;

    g_assert(slsi_ims_pdn_info_parse(&pdn, addr, dns, pcscf));
    g_assert_cmpuint(pdn.ip_type, == ,SLSI_IP_V6);
    assert_bytes(slsi_ims_msg_add_pdn_info(&pdn, SLSI_ADD_PDN_INITIAL, 0x23),
        expected_pdn_v6, sizeof(expected_pdn_v6));
}

static
void
test_add_pdn_changed(
    void)
{
    static const char* addr[] = { "2607:fb90:1:2::3", NULL };
    static const char* pcscf[] = { "fd00:976a::9", NULL };
    SlsiPdnInfo pdn;
    GBytes* b;
    gsize len;
    const guint8* d;

    g_assert(slsi_ims_pdn_info_parse(&pdn, addr, NULL, pcscf));
    b = slsi_ims_msg_add_pdn_info(&pdn, SLSI_ADD_PDN_PCSCF_CHANGED, 0x23);
    d = g_bytes_get_data(b, &len);
    g_assert_cmpuint(len, == ,663 + 16);
    g_assert_cmpuint(d[22], == ,17);    /* hdInternet */
    g_assert_cmpuint(d[24], == ,1);     /* regStyle */
    g_assert_cmpuint(d[25], == ,0);     /* pdnNew */
    g_assert_cmpuint(d[28] | (d[29] << 8), == ,0x23);
    g_assert_cmpuint(d[31], == ,2);     /* initType */
    g_bytes_unref(b);
}

static
void
test_add_pdn_max(
    void)
{
    const char* pcscf[SLSI_PCSCF_MAX + 2];
    static const char* addr[] = { "10.0.0.1", NULL };
    char* s[SLSI_PCSCF_MAX + 1];
    SlsiPdnInfo pdn;
    GBytes* b;
    guint i;

    for (i = 0; i < G_N_ELEMENTS(s); i++) {
        pcscf[i] = s[i] = g_strdup_printf("10.9.9.%u", i + 1);
    }
    pcscf[i] = NULL;
    g_assert(slsi_ims_pdn_info_parse(&pdn, addr, NULL, pcscf));
    g_assert_cmpuint(pdn.n_pcscf4, == ,SLSI_PCSCF_MAX);
    g_assert_cmpuint(pdn.pcscf4[SLSI_PCSCF_MAX - 1][3], == ,SLSI_PCSCF_MAX);
    b = slsi_ims_msg_add_pdn_info(&pdn, SLSI_ADD_PDN_INITIAL, 0x23);
    g_assert_cmpuint(g_bytes_get_size(b), == ,663 + 4 * SLSI_PCSCF_MAX);
    g_bytes_unref(b);
    for (i = 0; i < G_N_ELEMENTS(s); i++) {
        g_free(s[i]);
    }
}

static
void
test_pdn_parse(
    void)
{
    static const char* none[] = { "", "x", "1.2.3", "::g", "/24", NULL };
    static const char* a1[] = { "10.0.0.1", "10.0.0.2", NULL };
    static const char* a2[] = { "10.0.0.2", NULL };
    static const char* p1[] = { "fd00::1", NULL };
    static const char* p2[] = { "fd00::2", NULL };
    static const char* p3[] = { "fd00::2", "fd00::3", NULL };
    SlsiPdnInfo a, b;

    g_assert(!slsi_ims_pdn_info_parse(&a, none, none, none));
    g_assert(!slsi_ims_pdn_info_parse(&a, NULL, NULL, NULL));
    g_assert_cmpuint(a.n_pcscf4 + a.n_pcscf6, == ,0);

    /* The first address of a family counts */
    g_assert(slsi_ims_pdn_info_parse(&a, a1, NULL, p1));
    g_assert_cmpuint(a.addr4[3], == ,1);
    g_assert(slsi_ims_pdn_info_parse(&b, a1, NULL, p1));
    g_assert(slsi_ims_pdn_info_equal_addr(&a, &b));
    g_assert(slsi_ims_pdn_info_equal_pcscf(&a, &b));
    g_assert(slsi_ims_pdn_info_parse(&b, a2, NULL, p2));
    g_assert(!slsi_ims_pdn_info_equal_addr(&a, &b));
    g_assert(!slsi_ims_pdn_info_equal_pcscf(&a, &b));
    g_assert(slsi_ims_pdn_info_parse(&b, a1, NULL, p3));
    g_assert(!slsi_ims_pdn_info_equal_pcscf(&a, &b));
}

static
void
test_small(
    void)
{
    static const guint8 del_local[] = { 1, 2, 0 };
    static const guint8 del_network[] = { 1, 2, 1 };
    static const guint8 dereg[] = { 2, 0x7e, 0, 0 };
    static const guint8 reg_on[] = { 1, 0, 0, 0, 1, 0, 0, 0 };
    static const guint8 reg_off[] = { 0, 0, 0, 0, 0, 0, 0, 0 };

    assert_bytes(slsi_ims_msg_del_pdn_info(FALSE), del_local,
        sizeof(del_local));
    assert_bytes(slsi_ims_msg_del_pdn_info(TRUE), del_network,
        sizeof(del_network));
    assert_bytes(slsi_ims_msg_deregistration(), dereg, sizeof(dereg));
    assert_bytes(slsi_ims_msg_registration_state(TRUE), reg_on,
        sizeof(reg_on));
    assert_bytes(slsi_ims_msg_registration_state(FALSE), reg_off,
        sizeof(reg_off));
}

static
void
test_support_service(
    void)
{
    static const guint8 ind[] = { 1, 0, 0, 14, 1, 0x55 };
    static const guint8 resp[] = {
        1, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  20, 0, 0, 0,  5, 0, 0, 0
    };
    /* Protocol 2: bytes, then cell id (u64), LAC/TAC (i32), PLMN[7] */
    static const guint8 resp2[] = {
        1, 0, 0, 20, 5,  0x44, 0x33, 0x22, 0x11, 0, 0, 0, 0,
        0x34, 0x12, 0, 0,  '3', '1', '0', '2', '6', '0', 0
    };
    SlsiSupportService s;

    memset(&s, 0, sizeof(s));
    g_assert(slsi_ims_msg_parse_support_service_ind(ind, sizeof(ind), &s));
    g_assert_cmpuint(s.vops, == ,1);
    g_assert_cmpuint(s.rat, == ,14);
    g_assert_cmpuint(s.reg_state, == ,1);
    g_assert(!slsi_ims_msg_parse_support_service_ind(ind, 4, &s));

    memset(&s, 0, sizeof(s));
    g_assert(slsi_ims_msg_parse_support_service_resp(SLSI_PROTOCOL_1, resp,
        sizeof(resp), &s));
    g_assert_cmpuint(s.vops, == ,1);
    g_assert_cmpuint(s.rat, == ,20);
    g_assert_cmpuint(s.reg_state, == ,5);
    g_assert(!slsi_ims_msg_parse_support_service_resp(SLSI_PROTOCOL_1, resp,
        19, &s));
    g_assert_cmpuint(s.rat, == ,20);    /* left alone */

    memset(&s, 0, sizeof(s));
    g_assert(slsi_ims_msg_parse_support_service_resp(SLSI_PROTOCOL_2, resp2,
        sizeof(resp2), &s));
    g_assert_cmpuint(s.vops, == ,1);
    g_assert_cmpuint(s.rat, == ,20);
    g_assert_cmpuint(s.reg_state, == ,5);
    /* Without what follows too */
    memset(&s, 0, sizeof(s));
    g_assert(slsi_ims_msg_parse_support_service_resp(SLSI_PROTOCOL_2, resp2,
        5, &s));
    g_assert_cmpuint(s.rat, == ,20);
    g_assert_cmpuint(s.reg_state, == ,5);
    g_assert(!slsi_ims_msg_parse_support_service_resp(SLSI_PROTOCOL_2, resp2,
        4, &s));
    /* Protocol 1 reads a protocol 2 answer as nothing it can use */
    g_assert(!slsi_ims_msg_parse_support_service_resp(SLSI_PROTOCOL_1, resp2,
        5, &s));
}

static
void
test_registration(
    void)
{
    static const guint8 reg[] = {
        2, 3, 0, 0, 0, 0, 0, 0,     /* registered, VoLTE | SMS */
        3, 0, 2, 0,                 /* uri 3, reason 2 */
        's', 'i', 'p', 'o', 'k'
    };
    static const guint8 cut[] = {
        1, 0, 0, 0, 0, 0, 7, 0,
        10, 0, 0, 0,
        'a', 'b'
    };
    static const guint8 bare[] = { 1, 0, 0, 0, 0, 0, 12, 0, 0, 0, 0, 0 };
    SlsiRegistration r;

    g_assert(slsi_ims_msg_parse_registration(reg, sizeof(reg), &r));
    g_assert_cmpuint(r.state, == ,SLSI_REG_VOLTE_REGISTERED);
    g_assert_cmpuint(r.features, == ,SLSI_FEATURE_VOLTE | SLSI_FEATURE_SMSIP);
    g_assert_cmpuint(r.status, == ,SLSI_REG_STATUS_SUCCESS);
    g_assert_cmpstr(r.text, == ,"sipok");
    slsi_ims_registration_clear(&r);
    g_assert(!r.text);

    /* The strings are cut short */
    g_assert(slsi_ims_msg_parse_registration(cut, sizeof(cut), &r));
    g_assert_cmpuint(r.status, == ,SLSI_REG_STATUS_FAIL_403);
    g_assert_cmpstr(r.text, == ,"ab");
    slsi_ims_registration_clear(&r);

    g_assert(slsi_ims_msg_parse_registration(bare, sizeof(bare), &r));
    g_assert_cmpuint(r.status, == ,SLSI_REG_STATUS_FAIL_PCSCF_EXHAUSTED);
    g_assert(!r.text);
    g_assert(!slsi_ims_msg_parse_registration(bare, sizeof(bare) - 1, &r));
    g_assert(!r.text);
}

#define TEST_(name) "/ims_msg/" name

int
main(
    int argc,
    char* argv[])
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func(TEST_("stack"), test_stack);
    g_test_add_func(TEST_("menu_minimal"), test_menu_minimal);
    g_test_add_func(TEST_("menu_minimal_empty"), test_menu_minimal_empty);
    g_test_add_func(TEST_("menu_stock"), test_menu_stock);
    g_test_add_func(TEST_("oma_dm"), test_oma_dm);
    g_test_add_func(TEST_("add_pdn_dual"), test_add_pdn_dual);
    g_test_add_func(TEST_("add_pdn_v6"), test_add_pdn_v6);
    g_test_add_func(TEST_("add_pdn_changed"), test_add_pdn_changed);
    g_test_add_func(TEST_("add_pdn_max"), test_add_pdn_max);
    g_test_add_func(TEST_("pdn_parse"), test_pdn_parse);
    g_test_add_func(TEST_("small"), test_small);
    g_test_add_func(TEST_("support_service"), test_support_service);
    g_test_add_func(TEST_("registration"), test_registration);
    g_test_add_func(TEST_("throttled"), test_throttled);
    return g_test_run();
}
