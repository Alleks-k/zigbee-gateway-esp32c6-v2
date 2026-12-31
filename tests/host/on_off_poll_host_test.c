/* Runs the On/Off polling against simulated lamps and a simulated clock. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "esp_timer.h"
#include "gateway_zigbee_runtime_internal.h"

#define SECOND 1000u
#define MAX_ALARMS 64
#define MAX_ANSWERS 64
#define ANSWER_MS 20
/* The stack of the lamp repeats an answer that was lost on the way. */
#define STACK_QUESTIONS 16

typedef struct {
    uint16_t short_addr;
    bool powered;
    uint8_t on;
    uint8_t endpoint;
    uint16_t profile_id;
    bool no_descriptors;
    bool no_any_profile;
    int lost_answers;
    int lost_reads;
    int reads;
    uint8_t level; /* 0: no Level Control */
    int lost_level_reads;
    int level_reads;
    int late_reads; /* so many answers get lost at first */
    int late_level_reads;
} lamp_t;

static struct gateway_zigbee_runtime g_runtime;
static struct {
    esp_zb_callback_t cb;
    uint8_t param;
    uint32_t at;
} g_alarms[MAX_ALARMS];
static uint32_t g_now;
/* Answers on their way to the gateway: with the value that the lamp had when it was asked. */
static struct {
    bool used;
    bool level;
    lamp_t lamp;
    uint8_t tsn;
    uint32_t at;
} g_answers[MAX_ANSWERS];
static uint8_t g_tsn;
static uint32_t g_late_ms;
static lamp_t g_lamps[MAX_DEVICES];
static int g_lamp_count;
static int g_binds;
static int g_report_configs;
static int g_level_binds;
static int g_level_report_configs;
static int g_matches;
static uint32_t g_question_until[STACK_QUESTIONS];
static bool g_match_send_fails;
static uint8_t g_bound_endpoint;
static bool g_bind_answers_lost;
static esp_zb_zdp_status_t g_bind_status;

gateway_zigbee_runtime_handle_t gateway_zigbee_runtime_get_active(void)
{
    return &g_runtime;
}

int64_t esp_timer_get_time(void)
{
    return (int64_t)g_now * 1000;
}

void esp_zb_scheduler_alarm(esp_zb_callback_t cb, uint8_t param, uint32_t time)
{
    for (int i = 0; i < MAX_ALARMS; i++) {
        if (!g_alarms[i].cb) {
            g_alarms[i].cb = cb;
            g_alarms[i].param = param;
            g_alarms[i].at = g_now + time;
            return;
        }
    }
    assert(!"too many alarms");
}

void esp_zb_scheduler_alarm_cancel(esp_zb_callback_t cb, uint8_t param)
{
    for (int i = 0; i < MAX_ALARMS; i++) {
        if (g_alarms[i].cb == cb && g_alarms[i].param == param) {
            g_alarms[i].cb = NULL;
        }
    }
}

void esp_zb_get_long_address(esp_zb_ieee_addr_t addr)
{
    memset(addr, 9, sizeof(esp_zb_ieee_addr_t));
}

/*
 * The stack has room for 16 unanswered requests and keeps each for up to 65 s. Without room it loses a buffer. The
 * gateway must leave a few places for other requests.
 */
static int take_request_slot(void)
{
    int free_slot = -1;
    int used = 0;
    for (int i = 0; i < STACK_QUESTIONS; i++) {
        if (g_question_until[i] <= g_now) {
            free_slot = i;
        } else {
            used++;
        }
    }
    assert(used < 12);
    return free_slot;
}

/* As in the library: one call with the first match; no match is a success with endpoint 0xFF; no answer a timeout. */
esp_err_t esp_zb_zdo_match_cluster(esp_zb_zdo_match_desc_req_param_t *param, esp_zb_zdo_match_desc_callback_t cb, void *ctx)
{
    assert(param->num_in_clusters == 1 && param->num_out_clusters == 0);
    assert(param->cluster_list[0] == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF);
    g_matches++;
    int free_slot = take_request_slot();
    if (g_match_send_fails) {
        return ESP_ERR_NO_MEM;
    }
    for (int i = 0; i < g_lamp_count; i++) {
        lamp_t *lamp = &g_lamps[i];
        if (lamp->short_addr != param->dst_nwk_addr || !lamp->powered || lamp->no_descriptors) {
            continue;
        }
        if (lamp->lost_answers > 0) {
            lamp->lost_answers--;
            break;
        }
        bool match = param->profile_id == lamp->profile_id || (param->profile_id == 0xFFFF && !lamp->no_any_profile);
        cb(ESP_ZB_ZDP_STATUS_SUCCESS, match ? lamp->short_addr : 0xFFFF, match ? lamp->endpoint : 0xFF, ctx);
        return ESP_OK;
    }
    g_question_until[free_slot] = g_now + 65 * SECOND;
    cb(ESP_ZB_ZDP_STATUS_TIMEOUT, 0xFFFF, 0xFF, ctx);
    return ESP_OK;
}

void esp_zb_zdo_device_bind_req(esp_zb_zdo_bind_req_param_t *req, esp_zb_zdo_bind_callback_t cb, void *ctx)
{
    assert(req->cluster_id == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF || req->cluster_id == ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL);
    assert(req->dst_address_u.addr_long[0] == 9);
    *(req->cluster_id == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF ? &g_binds : &g_level_binds) += 1;
    g_bound_endpoint = req->src_endp;
    int free_slot = take_request_slot();
    for (int i = 0; i < g_lamp_count; i++) {
        if (g_lamps[i].short_addr == req->req_dst_addr && g_lamps[i].powered && !g_bind_answers_lost) {
            cb(g_bind_status, ctx);
            return;
        }
    }
    g_question_until[free_slot] = g_now + 65 * SECOND;
    cb(ESP_ZB_ZDP_STATUS_TIMEOUT, ctx);
}

uint8_t esp_zb_zcl_config_report_cmd_req(esp_zb_zcl_config_report_cmd_t *cmd)
{
    assert(cmd->record_number == 1);
    if (cmd->clusterID == ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL) {
        assert(cmd->record_field->attrType == ESP_ZB_ZCL_ATTR_TYPE_U8 && *(uint8_t *)cmd->record_field->reportable_change == 1);
        g_level_report_configs++;
        return 0;
    }
    assert(cmd->clusterID == ESP_ZB_ZCL_CLUSTER_ID_ON_OFF && cmd->record_field->attrType == ESP_ZB_ZCL_ATTR_TYPE_BOOL);
    g_report_configs++;
    return 0;
}

static void lamp_answers_state(lamp_t *lamp, int tsn)
{
    esp_zb_zcl_addr_t src = {.addr_type = ESP_ZB_ZCL_ADDR_TYPE_SHORT, .u.short_addr = lamp->short_addr};
    esp_zb_zcl_attribute_t attribute = {
        .id = ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID,
        .data = {.type = ESP_ZB_ZCL_ATTR_TYPE_BOOL, .size = 1, .value = &lamp->on},
    };
    on_off_handle_value(&g_runtime, &src, lamp->endpoint, &attribute, tsn);
}

static void lamp_sends_state(lamp_t *lamp)
{
    lamp_answers_state(lamp, ZCL_REPORT);
}

static void lamp_sends_level(lamp_t *lamp, uint8_t level, int tsn)
{
    esp_zb_zcl_addr_t src = {.addr_type = ESP_ZB_ZCL_ADDR_TYPE_SHORT, .u.short_addr = lamp->short_addr};
    esp_zb_zcl_attribute_t attribute = {
        .id = ESP_ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID,
        .data = {.type = ESP_ZB_ZCL_ATTR_TYPE_U8, .size = 1, .value = &level},
    };
    level_handle_value(&g_runtime, &src, lamp->endpoint, &attribute, tsn);
}

static void answer_later(const lamp_t *lamp, bool level, uint32_t delay)
{
    for (int i = 0; i < MAX_ANSWERS; i++) {
        if (!g_answers[i].used) {
            g_answers[i].used = true;
            g_answers[i].level = level;
            g_answers[i].lamp = *lamp;
            g_answers[i].tsn = g_tsn;
            g_answers[i].at = g_now + delay;
            return;
        }
    }
    assert(!"too many answers");
}

uint8_t esp_zb_zcl_read_attr_cmd_req(esp_zb_zcl_read_attr_cmd_t *cmd)
{
    assert(cmd->attr_number == 1 && cmd->attr_field[0] == ESP_ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID);
    g_tsn++;
    for (int i = 0; i < g_lamp_count; i++) {
        lamp_t *lamp = &g_lamps[i];
        if (lamp->short_addr != cmd->zcl_basic_cmd.dst_addr_u.addr_short || lamp->endpoint != cmd->zcl_basic_cmd.dst_endpoint) {
            continue;
        }
        if (cmd->clusterID == ESP_ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL) {
            lamp->level_reads++;
            if (lamp->lost_level_reads > 0) {
                lamp->lost_level_reads--;
            } else if (lamp->powered && lamp->level != 0) {
                answer_later(lamp, true, lamp->late_level_reads > 0 ? g_late_ms : ANSWER_MS);
                lamp->late_level_reads -= lamp->late_level_reads > 0;
            }
            continue;
        }
        lamp->reads++;
        if (lamp->lost_reads > 0) {
            lamp->lost_reads--;
        } else if (lamp->powered) {
            answer_later(lamp, false, lamp->late_reads > 0 ? g_late_ms : ANSWER_MS);
            lamp->late_reads -= lamp->late_reads > 0;
        }
    }
    return g_tsn;
}

static gateway_status_t lock_create(void *ctx, void **out_lock)
{
    (void)ctx;
    *out_lock = &g_runtime;
    return GATEWAY_STATUS_OK;
}

static void lock_noop(void *ctx, void *lock)
{
    (void)ctx;
    (void)lock;
}

static gateway_status_t repo_load(void *ctx, gateway_device_record_t *devices, size_t max_devices, int *device_count,
                                  bool *loaded)
{
    (void)ctx;
    (void)devices;
    (void)max_devices;
    *device_count = 0;
    *loaded = false;
    return GATEWAY_STATUS_OK;
}

static gateway_status_t repo_save(void *ctx, const gateway_device_record_t *devices, size_t max_devices, int device_count)
{
    (void)ctx;
    (void)devices;
    (void)max_devices;
    (void)device_count;
    return GATEWAY_STATUS_OK;
}

static void add_to_list(int lamp, uint16_t short_addr)
{
    gateway_ieee_addr_t ieee = {(uint8_t)(lamp + 1)};
    assert(device_service_add_with_ieee(g_runtime.device_service, short_addr, ieee) == GATEWAY_STATUS_OK);
}

static void set_up(int lamp_count)
{
    static const device_service_lock_port_t lock_port = {
        .create = lock_create, .destroy = lock_noop, .enter = lock_noop, .exit = lock_noop};
    static const device_service_repo_port_t repo_port = {.load = repo_load, .save = repo_save};
    device_service_init_params_t params = {.lock_port = &lock_port, .repo_port = &repo_port};

    if (g_runtime.device_service) {
        device_service_destroy(g_runtime.device_service);
    }
    memset(&g_runtime, 0, sizeof(g_runtime));
    memset(g_alarms, 0, sizeof(g_alarms));
    memset(g_lamps, 0, sizeof(g_lamps));
    memset(g_answers, 0, sizeof(g_answers));
    g_tsn = 0;
    g_late_ms = 6600;
    g_now = 0;
    g_binds = 0;
    g_report_configs = 0;
    g_level_binds = 0;
    g_level_report_configs = 0;
    g_matches = 0;
    memset(g_question_until, 0, sizeof(g_question_until));
    g_match_send_fails = false;
    g_bind_answers_lost = false;
    g_bind_status = ESP_ZB_ZDP_STATUS_SUCCESS;
    g_lamp_count = lamp_count;
    assert(device_service_create_with_params(&params, &g_runtime.device_service) == GATEWAY_STATUS_OK);
    assert(device_service_init(g_runtime.device_service) == GATEWAY_STATUS_OK);
    for (int i = 0; i < lamp_count; i++) {
        g_lamps[i] = (lamp_t){.short_addr = (uint16_t)(0x100 + i), .powered = true, .on = 1, .endpoint = 1, .profile_id = ESP_ZB_AF_HA_PROFILE_ID};
        add_to_list(i, g_lamps[i].short_addr);
    }
    on_off_poll_start(&g_runtime);
}

static void run_for(uint32_t ms)
{
    uint32_t end = g_now + ms;
    for (;;) {
        int next = -1;
        for (int i = 0; i < MAX_ALARMS; i++) {
            if (g_alarms[i].cb && (next < 0 || g_alarms[i].at < g_alarms[next].at)) {
                next = i;
            }
        }
        int answer = -1;
        for (int i = 0; i < MAX_ANSWERS; i++) {
            if (g_answers[i].used && (answer < 0 || g_answers[i].at < g_answers[answer].at)) {
                answer = i;
            }
        }
        if (answer >= 0 && g_answers[answer].at <= end && (next < 0 || g_answers[answer].at <= g_alarms[next].at)) {
            g_now = g_answers[answer].at;
            g_answers[answer].used = false;
            lamp_t lamp = g_answers[answer].lamp;
            if (g_answers[answer].level) {
                lamp_sends_level(&lamp, lamp.level, g_answers[answer].tsn);
            } else {
                lamp_answers_state(&lamp, g_answers[answer].tsn);
            }
            continue;
        }
        if (next < 0 || g_alarms[next].at > end) {
            break;
        }
        g_now = g_alarms[next].at;
        esp_zb_callback_t cb = g_alarms[next].cb;
        g_alarms[next].cb = NULL;
        cb(g_alarms[next].param);
    }
    g_now = end;
}

static gateway_on_off_state_t shown(uint16_t short_addr)
{
    return device_service_get_on_off(g_runtime.device_service, short_addr);
}

static void test_every_device_is_read_soon_after_start(void)
{
    set_up(MAX_DEVICES);
    run_for(10 * SECOND);
    for (int i = 0; i < MAX_DEVICES; i++) {
        assert(shown((uint16_t)(0x100 + i)) == GATEWAY_ON_OFF_ON);
    }
    assert(g_binds == MAX_DEVICES && g_report_configs == MAX_DEVICES);
}

static void test_reports_and_commands_update_the_state(void)
{
    set_up(1);
    run_for(10 * SECOND);
    g_lamps[0].on = 0;
    lamp_sends_state(&g_lamps[0]);
    run_for(100);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF);

    g_lamps[0].on = 1;
    on_off_read_soon(&g_runtime, 0x100, false);
    run_for(SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    assert(g_binds == 1);
}

static void test_power_loss_makes_the_state_unknown(void)
{
    set_up(1);
    run_for(10 * SECOND);
    g_lamps[0].powered = false;
    run_for(130 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_UNKNOWN);

    /* It keeps being asked, so it is noticed even without a new announce. */
    g_lamps[0].powered = true;
    run_for(31 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);
}

static void test_power_loss_right_after_an_announce(void)
{
    set_up(1);
    run_for(10 * SECOND);
    on_off_read_soon(&g_runtime, 0x100, true);
    g_lamps[0].powered = false;
    run_for(130 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_UNKNOWN);
}

static void test_two_lost_reads_do_not_matter(void)
{
    set_up(1);
    run_for(10 * SECOND);
    g_lamps[0].lost_reads = 2;
    for (int i = 0; i < 130; i++) {
        run_for(SECOND);
        assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    }
    assert(g_lamps[0].lost_reads == 0);
}

static void test_lost_first_read_is_retried_soon(void)
{
    set_up(1);
    g_lamps[0].lost_reads = 1;
    run_for(40 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);

    /* The same after a join, when the lamp comes back in another state. */
    g_lamps[0].on = 0;
    g_lamps[0].lost_reads = 1;
    on_off_read_soon(&g_runtime, 0x100, true);
    run_for(35 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF);
}

static void test_join_with_new_address_and_a_full_list(void)
{
    set_up(MAX_DEVICES);
    run_for(10 * SECOND);
    g_lamps[3].on = 0;
    g_lamps[3].short_addr = 0x999;
    /* As on the device: the announce is handled before the list learns the new address. */
    on_off_read_soon(&g_runtime, 0x999, true);
    add_to_list(3, 0x999);
    run_for(2 * SECOND);
    assert(shown(0x999) == GATEWAY_ON_OFF_OFF);
}

static void test_devices_that_never_answer_are_asked_rarely(void)
{
    set_up(1);
    g_lamps[0].powered = false;
    run_for(120 * SECOND);
    int reads = g_lamps[0].reads;
    assert(reads >= 3);
    run_for(3600 * SECOND);
    assert(g_lamps[0].reads - reads <= 13);
}

static void test_endpoint_is_found(void)
{
    set_up(2);
    g_lamps[0].endpoint = 11;
    assert(on_off_endpoint(&g_runtime, 0x100) == 1);
    run_for(10 * SECOND);
    assert(on_off_endpoint(&g_runtime, 0x100) == 11);
    assert(on_off_endpoint(&g_runtime, 0x101) == 1);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    assert(g_binds == 2);

    /* Asked once only, and another endpoint of the device does not change the state. */
    run_for(300 * SECOND);
    assert(g_matches == 2);
    lamp_t other = {.short_addr = 0x100, .endpoint = 12, .on = 0};
    lamp_sends_state(&other);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);

    /* After a new join the endpoint may be different. */
    g_lamps[0].endpoint = 5;
    on_off_read_soon(&g_runtime, 0x100, true);
    assert(on_off_endpoint(&g_runtime, 0x100) == 11);
    run_for(2 * SECOND);
    assert(on_off_endpoint(&g_runtime, 0x100) == 5);
    assert(g_bound_endpoint == 5);
}

static void test_endpoint_is_asked_again_if_the_device_was_off(void)
{
    set_up(1);
    g_lamps[0].endpoint = 11;
    g_lamps[0].powered = false;
    run_for(20 * SECOND);
    assert(on_off_endpoint(&g_runtime, 0x100) == 1);
    /* Without an announce it is noticed in one of the rare rounds, with an announce at once. */
    g_lamps[0].powered = true;
    run_for(310 * SECOND);
    assert(on_off_endpoint(&g_runtime, 0x100) == 11);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);
}

static void test_endpoint_changes_without_an_announce(void)
{
    set_up(1);
    run_for(10 * SECOND);
    g_lamps[0].endpoint = 11;
    run_for(160 * SECOND);
    assert(on_off_endpoint(&g_runtime, 0x100) == 11);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);
}

static void test_questions_fit_when_all_lamps_lose_power(void)
{
    set_up(MAX_DEVICES);
    run_for(10 * SECOND);
    for (int i = 0; i < MAX_DEVICES; i++) {
        g_lamps[i].powered = false;
    }
    /* The library stub checks the number of unanswered questions. */
    run_for(3600 * SECOND);
    assert(g_matches > MAX_DEVICES);
    for (int i = 0; i < MAX_DEVICES; i++) {
        g_lamps[i].powered = true;
    }
    run_for(31 * SECOND);
    for (int i = 0; i < MAX_DEVICES; i++) {
        assert(shown((uint16_t)(0x100 + i)) == GATEWAY_ON_OFF_ON);
    }

    /* The same from the start of the gateway. */
    set_up(MAX_DEVICES);
    for (int i = 0; i < MAX_DEVICES; i++) {
        g_lamps[i].powered = false;
    }
    run_for(3600 * SECOND);
}

static void test_questions_fit_when_lamps_flicker(void)
{
    set_up(MAX_DEVICES);
    run_for(10 * SECOND);
    for (int k = 0; k < 40; k++) {
        /* On long enough to announce, but not to answer. */
        for (int i = 0; i < MAX_DEVICES; i++) {
            on_off_read_soon(&g_runtime, g_lamps[i].short_addr, true);
            g_lamps[i].powered = false;
        }
        run_for(10 * SECOND);
    }
    for (int i = 0; i < MAX_DEVICES; i++) {
        g_lamps[i].powered = true;
        g_lamps[i].endpoint = 11;
        on_off_read_soon(&g_runtime, g_lamps[i].short_addr, true);
    }
    run_for(120 * SECOND);
    for (int i = 0; i < MAX_DEVICES; i++) {
        assert(on_off_endpoint(&g_runtime, g_lamps[i].short_addr) == 11);
        assert(shown(g_lamps[i].short_addr) == GATEWAY_ON_OFF_ON);
    }

    /* Commands to addresses that are not in the list. */
    for (int k = 0; k < 600; k++) {
        on_off_read_soon(&g_runtime, (uint16_t)(0x700 + k % 40), false);
        run_for(2 * SECOND);
    }
}

static void test_bind_requests_share_the_places(void)
{
    set_up(MAX_DEVICES);
    run_for(10 * SECOND);
    g_bind_answers_lost = true;
    for (int k = 0; k < 40; k++) {
        /* All lamps announce at once and answer the read, but not the request to bind. */
        for (int i = 0; i < MAX_DEVICES; i++) {
            on_off_read_soon(&g_runtime, g_lamps[i].short_addr, true);
        }
        run_for(10 * SECOND);
    }
    g_bind_answers_lost = false;
    int binds = g_binds;
    run_for(120 * SECOND);
    assert(g_binds > binds);
    /* Whoever did not get a place at first was set up later, and only once. */
    for (int i = 0; i < MAX_DEVICES; i++) {
        assert(g_runtime.on_off_poll[i].short_addr == 0 || g_runtime.on_off_poll[i].reporting);
    }
    binds = g_binds;
    run_for(300 * SECOND);
    assert(g_binds == binds);
}

static int places_taken(void)
{
    int taken = 0;
    for (int i = 0; i < MAX_OPEN_QUESTIONS; i++) {
        taken += g_runtime.question_until_us[i] > esp_timer_get_time();
    }
    return taken;
}

static void test_an_answer_frees_its_place(void)
{
    /* The second pass: the device refuses to bind, which is an answer too. */
    for (int pass = 0; pass < 2; pass++) {
        set_up(1);
        g_bind_status = pass == 0 ? ESP_ZB_ZDP_STATUS_SUCCESS : 0x84;
        run_for(10 * SECOND);
        for (int k = 0; k < 3 * MAX_OPEN_QUESTIONS; k++) {
            g_lamps[0].endpoint = (uint8_t)(1 + k);
            on_off_read_soon(&g_runtime, 0x100, true);
            run_for(2 * SECOND);
            assert(on_off_endpoint(&g_runtime, 0x100) == 1 + k);
            assert(g_binds == 2 + k && places_taken() == 0);
        }
    }

    /* An answer frees its own place, not that of a question without an answer. */
    set_up(2);
    g_lamps[0].powered = false;
    run_for(3 * SECOND);
    assert(g_binds == 1 && places_taken() == 1 && g_runtime.question_until_us[0] > esp_timer_get_time());
}

static void test_one_lost_answer_delays_the_endpoint_only_shortly(void)
{
    set_up(1);
    g_lamps[0].endpoint = 11;
    g_lamps[0].lost_answers = 1;
    run_for(10 * SECOND);
    assert(on_off_endpoint(&g_runtime, 0x100) == 11);

    g_lamps[0].endpoint = 12;
    g_lamps[0].lost_answers = 1;
    on_off_read_soon(&g_runtime, 0x100, true);
    run_for(35 * SECOND);
    assert(on_off_endpoint(&g_runtime, 0x100) == 12);
}

static void test_endpoint_is_forgotten_if_nothing_matches(void)
{
    set_up(1);
    g_lamps[0].endpoint = 11;
    run_for(10 * SECOND);
    g_lamps[0].endpoint = 1;
    g_lamps[0].profile_id = 0xC05E;
    g_lamps[0].no_any_profile = true;
    on_off_read_soon(&g_runtime, 0x100, true);
    g_lamps[0].on = 0;
    run_for(2 * SECOND);
    assert(on_off_endpoint(&g_runtime, 0x100) == 1);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF);
}

static void test_lamp_with_another_profile(void)
{
    set_up(2);
    g_lamps[0].endpoint = 11;
    g_lamps[0].profile_id = 0xC05E;
    /* This one never matches, but it works on endpoint 1. */
    g_lamps[1].profile_id = 0xC05E;
    g_lamps[1].no_any_profile = true;
    run_for(10 * SECOND);
    assert(on_off_endpoint(&g_runtime, 0x100) == 11);
    assert(on_off_endpoint(&g_runtime, 0x101) == 1);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON && shown(0x101) == GATEWAY_ON_OFF_ON);
    assert(g_matches == 4);
}

static void test_endpoint_1_is_tried_if_the_question_fails(void)
{
    for (int pass = 0; pass < 2; pass++) {
        set_up(1);
        g_lamps[0].no_descriptors = pass == 0;
        g_match_send_fails = pass == 1;
        run_for(10 * SECOND);
        assert(shown(0x100) == GATEWAY_ON_OFF_ON);
        assert(g_binds == 1 && g_matches == 1);
    }
}

static uint8_t shown_level(uint16_t short_addr)
{
    return device_service_get_level(g_runtime.device_service, short_addr);
}

static void test_brightness_is_found_and_followed(void)
{
    set_up(2);
    g_lamps[0].endpoint = 11;
    g_lamps[0].level = 200;
    run_for(10 * SECOND);
    assert(shown_level(0x100) == 200 && shown_level(0x101) == GATEWAY_LEVEL_NONE);
    assert(g_level_binds == 1 && g_level_report_configs == 1 && g_binds == 2);

    /* The steps on the way to the new brightness are not shown. */
    g_lamps[0].level = 90;
    lamp_sends_level(&g_lamps[0], 1, ZCL_REPORT);
    assert(shown_level(0x100) == 200);
    run_for(SECOND);
    assert(shown_level(0x100) == 90);

    /* A report of the known brightness causes no traffic. */
    int reads = g_lamps[0].reads;
    lamp_sends_level(&g_lamps[0], 90, ZCL_REPORT);
    run_for(SECOND);
    assert(g_lamps[0].reads == reads);

    g_lamps[0].level = 255;
    on_off_read_soon(&g_runtime, 0x100, false);
    run_for(SECOND);
    assert(shown_level(0x100) == 254);
    g_lamps[0].level = 1;
    on_off_read_soon(&g_runtime, 0x100, false);
    run_for(SECOND);
    assert(shown_level(0x100) == 1);
    lamp_t other = {.short_addr = 0x100, .endpoint = 12};
    lamp_sends_level(&other, 50, g_runtime.on_off_poll[0].level_reads.last);
    assert(shown_level(0x100) == 1);
}

static void test_lamp_without_brightness_is_asked_rarely(void)
{
    set_up(1);
    run_for(3600 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON && shown_level(0x100) == GATEWAY_LEVEL_NONE);
    assert(g_lamps[0].level_reads >= 10 && g_lamps[0].level_reads <= 16 && g_level_binds == 0);
    /* If the answers were only lost, the brightness is found later. */
    g_lamps[0].level = 70;
    run_for(340 * SECOND);
    assert(shown_level(0x100) == 70);
}

static void test_brightness_survives_lost_answers_and_reports(void)
{
    set_up(1);
    g_lamps[0].level = 70;
    run_for(10 * SECOND);
    g_lamps[0].lost_level_reads = 2;
    for (int i = 0; i < 20; i++) {
        /* The button on the lamp. */
        g_lamps[0].on ^= 1;
        lamp_sends_state(&g_lamps[0]);
        run_for(100);
        assert(shown_level(0x100) == 70);
    }
    run_for(100 * SECOND);
    assert(g_lamps[0].lost_level_reads == 0 && shown_level(0x100) == 70);

    /* Other firmware without brightness. */
    g_lamps[0].level = 0;
    run_for(100 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON && shown_level(0x100) == GATEWAY_LEVEL_NONE);
}

static void test_brightness_after_power_loss(void)
{
    set_up(1);
    g_lamps[0].level = 70;
    run_for(10 * SECOND);
    g_lamps[0].powered = false;
    int level_reads = g_lamps[0].level_reads;
    run_for(3600 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_UNKNOWN && shown_level(0x100) == 70);
    /* No extra traffic for a lamp without power. */
    assert(g_lamps[0].level_reads - level_reads <= 1);
    /* It is read together with the first answer, not a round later. */
    g_lamps[0].powered = true;
    g_lamps[0].level = 30;
    while (shown(0x100) == GATEWAY_ON_OFF_UNKNOWN) {
        run_for(100);
    }
    assert(shown_level(0x100) == 30);
}

static void command(lamp_t *lamp, uint8_t on, uint8_t level)
{
    lamp->on = on;
    lamp->level = level;
    on_off_read_soon(&g_runtime, lamp->short_addr, false);
}

/* As it happened with a real lamp: the answer to the read after OFF came when the lamp was on again. */
static void test_a_late_answer_does_not_bring_the_old_state_back(void)
{
    set_up(1);
    g_lamps[0].level = 70;
    run_for(10 * SECOND);
    g_lamps[0].late_reads = 2;
    g_lamps[0].late_level_reads = 2;
    command(&g_lamps[0], 0, 70);
    run_for(500);
    command(&g_lamps[0], 1, 30);
    for (int i = 0; i < 200; i++) {
        run_for(100);
        assert(shown(0x100) == GATEWAY_ON_OFF_ON);
        assert(i < 20 || shown_level(0x100) == 30);
    }

    /* The same if the lamp was switched on with its button. */
    g_lamps[0].late_reads = 2;
    command(&g_lamps[0], 0, 30);
    lamp_sends_state(&g_lamps[0]);
    run_for(2 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF);
    g_lamps[0].on = 1;
    lamp_sends_state(&g_lamps[0]);
    for (int i = 0; i < 100; i++) {
        run_for(100);
        assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    }
}

static void test_a_late_report_does_not_bring_the_old_state_back(void)
{
    set_up(1);
    run_for(10 * SECOND);
    lamp_t before = g_lamps[0];
    before.on = 0;
    int reads = g_lamps[0].reads;
    lamp_sends_state(&before);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    run_for(2 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON && g_lamps[0].reads == reads + 1);
}

static void test_a_lost_answer_is_asked_for_again(void)
{
    set_up(1);
    g_lamps[0].level = 70;
    run_for(10 * SECOND);
    g_lamps[0].lost_reads = 1;
    g_lamps[0].lost_level_reads = 1;
    command(&g_lamps[0], 0, 30);
    run_for(1500);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF && shown_level(0x100) == 30);

    /* If no answer comes soon, a late one is still good: nothing has changed since. */
    g_lamps[0].late_reads = 2;
    command(&g_lamps[0], 1, 30);
    run_for(7500);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);

    /* A lamp without power is asked once for a command. */
    g_lamps[0].powered = false;
    run_for(130 * SECOND);
    int reads = g_lamps[0].reads;
    on_off_read_soon(&g_runtime, 0x100, false);
    run_for(2 * SECOND);
    assert(g_lamps[0].reads - reads <= 2);
}

static void test_a_report_with_a_lost_answer(void)
{
    set_up(1);
    run_for(10 * SECOND);
    g_lamps[0].on = 0;
    g_lamps[0].lost_reads = 1;
    lamp_sends_state(&g_lamps[0]);
    run_for(1100);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF);

    /* The first sign of life after an absence is shown at once. */
    g_lamps[0].powered = false;
    run_for(130 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_UNKNOWN);
    lamp_sends_state(&g_lamps[0]);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF);
}

static void test_a_device_that_only_reports(void)
{
    set_up(1);
    g_lamps[0].lost_reads = 1000000;
    run_for(10 * SECOND);
    for (int i = 0; i < 10; i++) {
        g_lamps[0].on ^= 1;
        lamp_sends_state(&g_lamps[0]);
        assert(shown(0x100) == (g_lamps[0].on ? GATEWAY_ON_OFF_ON : GATEWAY_ON_OFF_OFF));
        run_for(SECOND);
    }
}

static void test_brightness_after_a_short_power_loss(void)
{
    set_up(1);
    g_lamps[0].level = 70;
    run_for(10 * SECOND);
    g_lamps[0].powered = false;
    run_for(80 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON && g_runtime.on_off_poll[0].unanswered > 1);
    g_lamps[0].powered = true;
    g_lamps[0].on = 0;
    g_lamps[0].level = 30;
    lamp_sends_state(&g_lamps[0]);
    run_for(200);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF && shown_level(0x100) == 30);
}

/* The old answer comes when the answer to the next read is still on its way. */
static void test_a_late_answer_comes_before_the_next_one(void)
{
    set_up(1);
    g_lamps[0].level = 70;
    run_for(10 * SECOND);
    g_late_ms = 3000;
    g_lamps[0].late_reads = 4;
    g_lamps[0].late_level_reads = 4;
    command(&g_lamps[0], 0, 70);
    run_for(2700);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    command(&g_lamps[0], 1, 30);
    for (int i = 0; i < 60; i++) {
        run_for(100);
        assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    }
    assert(shown_level(0x100) == 30);

    /* A command whose old brightness comes late. */
    g_lamps[0].late_level_reads = 2;
    command(&g_lamps[0], 1, 50);
    run_for(3100);
    command(&g_lamps[0], 1, 90);
    for (int i = 0; i < 60; i++) {
        run_for(100);
        assert(shown_level(0x100) != 50);
    }
    assert(shown_level(0x100) == 90);
}

/* The second report is equal to the shown state, but the answers on their way are about the state in between. */
static void test_two_quick_changes_on_the_lamp(void)
{
    set_up(1);
    g_lamps[0].level = 100;
    run_for(10 * SECOND);
    g_late_ms = 3000;
    g_lamps[0].late_reads = 4;
    g_lamps[0].on = 0;
    lamp_sends_state(&g_lamps[0]);
    run_for(2 * SECOND);
    g_lamps[0].on = 1;
    lamp_sends_state(&g_lamps[0]);
    for (int i = 0; i < 60; i++) {
        run_for(100);
        assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    }

    g_lamps[0].late_level_reads = 4;
    g_lamps[0].level = 30;
    lamp_sends_level(&g_lamps[0], 30, ZCL_REPORT);
    run_for(2 * SECOND);
    g_lamps[0].level = 100;
    lamp_sends_level(&g_lamps[0], 100, ZCL_REPORT);
    for (int i = 0; i < 60; i++) {
        run_for(100);
        assert(shown_level(0x100) == 100);
    }
}

/* Reads on their way at the same time: the answers count in the order of the reads. */
static void test_answers_in_the_wrong_order(void)
{
    set_up(1);
    run_for(10 * SECOND);
    lamp_t off = g_lamps[0];
    off.on = 0;
    g_lamps[0].lost_reads = 2;
    on_off_read_soon(&g_runtime, 0x100, false);
    run_for(1500);
    const zcl_reads_t *reads = &g_runtime.on_off_poll[0].on_off_reads;
    uint8_t first = reads->first;
    uint8_t last = reads->last;
    assert(reads->open && first != last);
    lamp_answers_state(&off, (uint8_t)(last + 1));
    assert(shown(0x100) == GATEWAY_ON_OFF_ON && reads->open);
    lamp_answers_state(&g_lamps[0], first);
    assert(reads->open);
    lamp_answers_state(&off, first);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    lamp_answers_state(&off, last);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF && !reads->open);
}

static void test_a_brightness_report_does_not_delay_the_state(void)
{
    set_up(1);
    g_lamps[0].level = 70;
    run_for(10 * SECOND);
    g_lamps[0].on = 0;
    lamp_sends_state(&g_lamps[0]);
    lamp_sends_level(&g_lamps[0], 1, ZCL_REPORT);
    run_for(100);
    assert(shown(0x100) == GATEWAY_ON_OFF_OFF);
}

static void test_a_late_brightness_is_better_than_none(void)
{
    set_up(1);
    run_for(60 * SECOND);
    assert(shown_level(0x100) == GATEWAY_LEVEL_NONE);
    lamp_t late = g_lamps[0];
    lamp_sends_level(&late, 70, (uint8_t)(g_tsn - 90));
    assert(shown_level(0x100) == 70);
}

static void test_a_late_answer_shows_that_the_device_is_there(void)
{
    set_up(1);
    run_for(10 * SECOND);
    g_runtime.on_off_poll[0].unanswered = 3;
    g_runtime.on_off_poll[0].on_off_reads.open = false;
    lamp_answers_state(&g_lamps[0], g_tsn);
    assert(g_runtime.on_off_poll[0].unanswered < 3);
}

static void test_a_lamp_that_may_be_away_is_not_asked_again(void)
{
    set_up(1);
    run_for(10 * SECOND);
    g_lamps[0].powered = false;
    run_for(70 * SECOND);
    assert(shown(0x100) == GATEWAY_ON_OFF_ON);
    int reads = g_lamps[0].reads;
    on_off_read_soon(&g_runtime, 0x100, false);
    run_for(3 * SECOND);
    assert(g_lamps[0].reads == reads + 1);
}

/* The transaction numbers are shared by all devices and start over after 255. */
static void test_transaction_numbers_start_over(void)
{
    set_up(1);
    g_lamps[0].level = 70;
    run_for(10 * SECOND);
    for (int i = 0; i < 600; i++) {
        g_tsn = (uint8_t)(g_tsn + i % 50);
        g_lamps[0].lost_reads = i % 7 == 0 ? 2 : 0;
        command(&g_lamps[0], (uint8_t)(i % 2), (uint8_t)(2 + i % 200));
        run_for(i % 7 == 0 ? 35 * SECOND : 600);
        assert(shown(0x100) == (i % 2 ? GATEWAY_ON_OFF_ON : GATEWAY_ON_OFF_OFF));
        assert(shown_level(0x100) == 2 + i % 200);
    }
}

static void test_brightness_reports_share_the_places(void)
{
    set_up(MAX_DEVICES);
    for (int i = 0; i < MAX_DEVICES; i++) {
        g_lamps[i].level = 70;
    }
    g_bind_answers_lost = true;
    run_for(300 * SECOND);
    g_bind_answers_lost = false;
    run_for(300 * SECOND);
    for (int i = 0; i < MAX_DEVICES; i++) {
        assert(g_runtime.on_off_poll[i].reporting && g_runtime.on_off_poll[i].level_reporting);
    }
}

int main(void)
{
    printf("Running host tests: on_off_poll_host_test\n");
    test_every_device_is_read_soon_after_start();
    test_reports_and_commands_update_the_state();
    test_power_loss_makes_the_state_unknown();
    test_power_loss_right_after_an_announce();
    test_two_lost_reads_do_not_matter();
    test_lost_first_read_is_retried_soon();
    test_join_with_new_address_and_a_full_list();
    test_devices_that_never_answer_are_asked_rarely();
    test_endpoint_is_found();
    test_endpoint_is_asked_again_if_the_device_was_off();
    test_endpoint_changes_without_an_announce();
    test_questions_fit_when_all_lamps_lose_power();
    test_questions_fit_when_lamps_flicker();
    test_bind_requests_share_the_places();
    test_an_answer_frees_its_place();
    test_one_lost_answer_delays_the_endpoint_only_shortly();
    test_endpoint_is_forgotten_if_nothing_matches();
    test_lamp_with_another_profile();
    test_endpoint_1_is_tried_if_the_question_fails();
    test_brightness_is_found_and_followed();
    test_lamp_without_brightness_is_asked_rarely();
    test_brightness_survives_lost_answers_and_reports();
    test_brightness_after_power_loss();
    test_brightness_reports_share_the_places();
    test_a_late_answer_does_not_bring_the_old_state_back();
    test_a_late_report_does_not_bring_the_old_state_back();
    test_a_lost_answer_is_asked_for_again();
    test_a_report_with_a_lost_answer();
    test_a_device_that_only_reports();
    test_brightness_after_a_short_power_loss();
    test_transaction_numbers_start_over();
    test_a_late_answer_comes_before_the_next_one();
    test_two_quick_changes_on_the_lamp();
    test_answers_in_the_wrong_order();
    test_a_brightness_report_does_not_delay_the_state();
    test_a_late_brightness_is_better_than_none();
    test_a_late_answer_shows_that_the_device_is_there();
    test_a_lamp_that_may_be_away_is_not_asked_again();
    printf("Host tests passed: on_off_poll_host_test\n");
    return 0;
}
