/*
 * End-to-end host unit test for production button.c boot-held handling:
 * drives button_init() and check_button_level() directly against button_fsm.c
 * with explicit GPIO/BLE/kernel hardware doubles.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                            \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

#define CONFIG_LOG_DEFAULT_LEVEL 0
#define FUNC_NORETURN
#define CLAMP(val, low, high) (((val) <= (low)) ? (low) : (((val) >= (high)) ? (high) : (val)))
#define BIT(n) (1U << (n))
#define LOG_PRINTK(...) ((void) 0)

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>

struct k_work {
    void (*handler)(struct k_work *work);
};

struct k_work_delayable {
    struct k_work work;
    int64_t due_ms;
    bool scheduled;
};

#define K_WORK_DELAYABLE_DEFINE(name, fn)                                                                              \
    struct k_work_delayable name = {.work = {.handler = (fn)}, .due_ms = -1, .scheduled = false}

struct device z_stub_dev_gpio1 = {.name = "gpio1"};
struct device z_stub_dev_spi3 = {.name = "spi3"};
static struct device z_stub_dev_buttons = {.name = "buttons"};
#undef DEVICE_DT_GET
#define DEVICE_DT_GET(node) (&z_stub_dev_buttons)

int64_t z_stub_now_ms;

static struct bt_conn test_conn = {.id = 1, .mtu = 247, .subscribed = true, .refs = 0};
static struct bt_conn *active_conn = &test_conn;
static int sim_btn_pin;
static bool sim_charging;
static bool btn_configured_input;
static unsigned power_off_requests;
static unsigned work_reschedules;
static unsigned notify_count;
static uint8_t last_notify_code;
static void (*during_shutdown)(void);

bool is_off;

static int k_work_schedule(struct k_work_delayable *dwork, k_timeout_t delay)
{
    dwork->due_ms = z_stub_now_ms + delay.ticks;
    dwork->scheduled = true;
    return 1;
}

static int k_work_reschedule(struct k_work_delayable *dwork, k_timeout_t delay)
{
    dwork->due_ms = z_stub_now_ms + delay.ticks;
    dwork->scheduled = true;
    work_reschedules++;
    return 1;
}

static int k_work_cancel_delayable(struct k_work_delayable *dwork)
{
    dwork->scheduled = false;
    dwork->due_ms = -1;
    return 0;
}

int gpio_pin_configure(const struct device *port, uint32_t pin, uint32_t flags)
{
    ARG_UNUSED(port);
    ARG_UNUSED(pin);
    ARG_UNUSED(flags);
    return 0;
}

int gpio_pin_configure_dt(const struct gpio_dt_spec *spec, uint32_t extra_flags)
{
    ARG_UNUSED(spec);
    if (extra_flags == GPIO_INPUT) {
        btn_configured_input = true;
    }
    return 0;
}

int gpio_pin_set_dt(const struct gpio_dt_spec *spec, int value)
{
    ARG_UNUSED(spec);
    ARG_UNUSED(value);
    return 0;
}

int gpio_pin_set_raw(const struct device *port, uint32_t pin, int value)
{
    ARG_UNUSED(port);
    ARG_UNUSED(pin);
    ARG_UNUSED(value);
    return 0;
}

int gpio_pin_get_dt(const struct gpio_dt_spec *spec)
{
    ARG_UNUSED(spec);
    CHECK(btn_configured_input);
    return sim_btn_pin;
}

int gpio_pin_interrupt_configure_dt(const struct gpio_dt_spec *spec, uint32_t flags)
{
    ARG_UNUSED(spec);
    ARG_UNUSED(flags);
    return 0;
}

void gpio_init_callback(struct gpio_callback *cb,
                        void (*handler)(const struct device *, struct gpio_callback *, uint32_t),
                        uint32_t pin_mask)
{
    cb->handler = handler;
    cb->pin_mask = pin_mask;
}

int gpio_add_callback(const struct device *port, struct gpio_callback *cb)
{
    ARG_UNUSED(port);
    ARG_UNUSED(cb);
    return 0;
}

int gpio_remove_callback(const struct device *port, struct gpio_callback *cb)
{
    ARG_UNUSED(port);
    ARG_UNUSED(cb);
    return 0;
}

int pm_device_runtime_get(const struct device *dev)
{
    ARG_UNUSED(dev);
    return 0;
}

int pm_device_runtime_put(const struct device *dev)
{
    ARG_UNUSED(dev);
    return 0;
}

static int bt_gatt_service_register(struct bt_gatt_service *svc)
{
    ARG_UNUSED(svc);
    return 0;
}

struct bt_conn *bt_conn_ref(struct bt_conn *conn)
{
    conn->refs++;
    return conn;
}

void bt_conn_unref(struct bt_conn *conn)
{
    CHECK(conn && conn->refs > 0);
    conn->refs--;
}

int bt_gatt_notify(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *data, uint16_t len)
{
    ARG_UNUSED(attr);
    CHECK(conn != NULL && data != NULL && len > 0);
    notify_count++;
    last_notify_code = ((const uint8_t *) data)[0];
    return 0;
}

ssize_t bt_gatt_attr_read(struct bt_conn *conn,
                          const struct bt_gatt_attr *attr,
                          void *buf,
                          uint16_t buf_len,
                          uint16_t offset,
                          const void *value,
                          size_t value_len)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(attr);
    ARG_UNUSED(buf);
    ARG_UNUSED(buf_len);
    ARG_UNUSED(offset);
    ARG_UNUSED(value);
    ARG_UNUSED(value_len);
    return 0;
}

struct bt_conn *get_current_connection_ref(void)
{
    return active_conn ? bt_conn_ref(active_conn) : NULL;
}

bool transport_audio_streaming(struct bt_conn *conn)
{
    ARG_UNUSED(conn);
    return false;
}

void transport_request_power_off(void)
{
    power_off_requests++;
}

int transport_off(void)
{
    if (during_shutdown) {
        during_shutdown();
    }
    return 0;
}

uint32_t mic_capture_frame(void)
{
    return 0;
}

void mic_off(void) {}
void led_off(void) {}
void lsm6dsl_time_prepare_for_system_off(void) {}
void lsm6dsl_power_off(void) {}
void watchdog_feed(void) {}
int watchdog_deinit(void)
{
    return 0;
}
void omi_wdog_supervisor_shutdown_bypass(bool bypass)
{
    ARG_UNUSED(bypass);
}
void battery_prepare_system_off(void) {}
bool battery_charging_active(void)
{
    return sim_charging;
}
bool battery_power_present(void)
{
    return sim_charging;
}
int dock_wake_enter_system_off(bool button_still_held)
{
    ARG_UNUSED(button_still_held);
    return 0;
}
void sys_poweroff(void) {}
void sys_reboot(int type)
{
    ARG_UNUSED(type);
}
void sd_begin_shutdown(void) {}
bool is_sd_on(void)
{
    return false;
}
int app_sd_off(void)
{
    return 0;
}

/* Compile production button.c verbatim against the doubles above. */
#include "../omi/src/lib/core/button.c"

static void reset_env(int initial_pin, bool charging)
{
    atomic_clear(&button_initialized);
    atomic_clear(&was_pressed);
    atomic_clear(&waiting_frames);
    atomic_clear(&button_edge_armed);
    atomic_clear(&shutting_down);
    atomic_clear(&critical_shutdown);
    is_off = false;
    during_shutdown = NULL;
    memset(taps, 0, sizeof(taps));
    current_button_state = IDLE;
    final_button_state[0] = 0;
    final_button_state[1] = 0;
    btn_configured_input = false;
    sim_btn_pin = initial_pin;
    sim_charging = charging;
    z_stub_now_ms = 0;
    power_off_requests = 0;
    work_reschedules = 0;
    notify_count = 0;
    last_notify_code = 0;
    button_work.scheduled = false;
    button_work.due_ms = -1;
    tap_work.scheduled = false;
    tap_work.due_ms = -1;
    test_conn.refs = 0;
}

static void step_poll(int64_t advance_ms)
{
    z_stub_now_ms += advance_ms;
    button_work.scheduled = false;
    check_button_level(&button_work.work);
    if (tap_work.scheduled && tap_work.due_ms <= z_stub_now_ms) {
        tap_work.scheduled = false;
        service_taps(&tap_work.work);
    }
}

static void test_init_states_pressed_vs_released(void)
{
    /* Pin reading pressed at init -> FSM starts in OMI_BTN_WAIT_RELEASE. */
    reset_env(1, false);
    CHECK(button_init() == 0);
    CHECK(btn_configured_input);
    CHECK(button_gesture_fsm.state == OMI_BTN_WAIT_RELEASE);

    /* Pin reading released at init -> FSM starts in OMI_BTN_IDLE. */
    reset_env(0, false);
    CHECK(button_init() == 0);
    CHECK(btn_configured_input);
    CHECK(button_gesture_fsm.state == OMI_BTN_IDLE);
}

static void test_jammed_boot_hold_then_release_and_gestures(bool on_charger)
{
    reset_env(1, on_charger);
    CHECK(button_init() == 0);
    CHECK(button_gesture_fsm.state == OMI_BTN_WAIT_RELEASE);

    /* Feed jammed pressed button through check_button_level() for 12 s (4x LONG_PRESS_TIME). */
    for (int i = 0; i < 300; i++) {
        step_poll(BUTTON_CHECK_INTERVAL);
        CHECK(button_gesture_fsm.state == OMI_BTN_WAIT_RELEASE);
        CHECK(notify_count == 0);
        CHECK(power_off_requests == 0);
        CHECK(button_work.scheduled);
    }
    CHECK(work_reschedules == 300);

    /* First release returns to IDLE with no event and no power-off request. */
    sim_btn_pin = 0;
    step_poll(BUTTON_CHECK_INTERVAL);
    CHECK(button_gesture_fsm.state == OMI_BTN_IDLE);
    CHECK(notify_count == 0);
    CHECK(power_off_requests == 0);

    /* Stay released for 1 s: still no spurious tap or release event. */
    for (int i = 0; i < 25; i++) {
        step_poll(BUTTON_CHECK_INTERVAL);
    }
    CHECK(notify_count == 0);
    CHECK(power_off_requests == 0);

    /* Gesture 1: single tap (80 ms press, then 600 ms double-tap window expires). */
    sim_btn_pin = 1;
    step_poll(BUTTON_CHECK_INTERVAL);
    step_poll(BUTTON_CHECK_INTERVAL);
    sim_btn_pin = 0;
    for (int i = 0; i < 16; i++) {
        step_poll(BUTTON_CHECK_INTERVAL);
    }
    CHECK(notify_count == 1);
    CHECK(last_notify_code == SINGLE_TAP);
    CHECK(power_off_requests == 0);

    /* Gesture 2: double tap (80 ms press, 400 ms gap, 80 ms press, release). */
    sim_btn_pin = 1;
    step_poll(BUTTON_CHECK_INTERVAL);
    step_poll(BUTTON_CHECK_INTERVAL);
    sim_btn_pin = 0;
    for (int i = 0; i < 10; i++) {
        step_poll(BUTTON_CHECK_INTERVAL);
    }
    sim_btn_pin = 1;
    step_poll(BUTTON_CHECK_INTERVAL);
    step_poll(BUTTON_CHECK_INTERVAL);
    sim_btn_pin = 0;
    step_poll(BUTTON_CHECK_INTERVAL);
    CHECK(notify_count == 2);
    CHECK(last_notify_code == DOUBLE_TAP);
    CHECK(power_off_requests == 0);

    /* Gesture 3: medium hold (480 ms >= TAP_THRESHOLD) emits BUTTON_RELEASE on release. */
    sim_btn_pin = 1;
    for (int i = 0; i < 12; i++) {
        step_poll(BUTTON_CHECK_INTERVAL);
    }
    CHECK(notify_count == 2);
    sim_btn_pin = 0;
    step_poll(BUTTON_CHECK_INTERVAL);
    CHECK(notify_count == 3);
    CHECK(last_notify_code == BUTTON_RELEASE);
    CHECK(get_current_button_state() == GRACE);
    CHECK(power_off_requests == 0);

    /* Gesture 4: 3000 ms long press triggers transport_request_power_off() and stops rescheduling. */
    sim_btn_pin = 1;
    step_poll(BUTTON_CHECK_INTERVAL); /* t_enter */
    for (int i = 0; i < 74; i++) {
        step_poll(BUTTON_CHECK_INTERVAL); /* +2960 ms */
        CHECK(power_off_requests == 0);
    }
    step_poll(BUTTON_CHECK_INTERVAL); /* +3000 ms */
    CHECK(power_off_requests == 1);
    CHECK(!button_work.scheduled);
    CHECK(test_conn.refs == 0);
}

static void test_released_at_boot_long_press_works_immediately(void)
{
    reset_env(0, false);
    CHECK(button_init() == 0);
    CHECK(button_gesture_fsm.state == OMI_BTN_IDLE);

    sim_btn_pin = 1;
    step_poll(BUTTON_CHECK_INTERVAL);
    for (int i = 0; i < 74; i++) {
        step_poll(BUTTON_CHECK_INTERVAL);
        CHECK(power_off_requests == 0);
    }
    step_poll(BUTTON_CHECK_INTERVAL);
    CHECK(power_off_requests == 1);
    CHECK(test_conn.refs == 0);
}

/* Run button_work when due, as the workqueue would, until until_ms. */
static void run_button_until(int64_t until_ms)
{
    while (button_work.scheduled && button_work.due_ms <= until_ms) {
        z_stub_now_ms = button_work.due_ms;
        button_work.scheduled = false;
        check_button_level(&button_work.work);
        if (tap_work.scheduled && tap_work.due_ms <= z_stub_now_ms) {
            tap_work.scheduled = false;
            service_taps(&tap_work.work);
        }
    }
    z_stub_now_ms = until_ms;
}

static void edge(int64_t at_ms, int level)
{
    run_button_until(at_ms);
    sim_btn_pin = level;
    button_gpio_callback(NULL, &button_cb_data, 0);
}

static void test_edge_starts_sampling_and_idle_is_quiet(void)
{
    reset_env(0, false);
    CHECK(button_init() == 0);
    activate_button_work();

    /* Idle: about one wake a second instead of 25. */
    run_button_until(1000);
    int before = work_reschedules;
    run_button_until(11000);
    CHECK(work_reschedules - before <= 11);

    /* A bouncing double tap is one double tap, and nothing else. */
    edge(12100, 1);
    edge(12101, 0);
    edge(12103, 1);
    edge(12200, 0);
    edge(12202, 1);
    edge(12203, 0);
    edge(12400, 1);
    edge(12500, 0);
    run_button_until(12600);
    CHECK(notify_count == 1);
    CHECK(last_notify_code == DOUBLE_TAP);
    CHECK(button_gesture_fsm.state == OMI_BTN_IDLE);
    run_button_until(20000);
    CHECK(notify_count == 1);

    /* A short tap between two slow polls is still seen. */
    edge(20300, 1);
    edge(20325, 0);
    run_button_until(22000);
    CHECK(notify_count == 2);
    CHECK(last_notify_code == SINGLE_TAP);

    /* A press whose edge was lost is picked up by the slow poll. */
    sim_btn_pin = 1;
    run_button_until(27000);
    CHECK(power_off_requests == 1);

    /* After the power-off request no edge restarts sampling. */
    CHECK(!button_work.scheduled);
    edge(27100, 0);
    CHECK(!button_work.scheduled);
    CHECK(test_conn.refs == 0);
}

static unsigned shutdown_edges;

static void tap_during_shutdown(void)
{
    CHECK(atomic_get(&shutting_down) == 1);
    CHECK(atomic_get(&button_edge_armed) == 1);
    CHECK(!button_work.scheduled);
    edge(z_stub_now_ms + 10, 1);
    CHECK(!button_work.scheduled);
    edge(z_stub_now_ms + 100, 0);
    CHECK(!button_work.scheduled);
    run_button_until(z_stub_now_ms + 2000);
    CHECK(notify_count == 0);
    shutdown_edges++;
}

/* A shutdown from the app or a critical battery finds the button idle and armed. */
static void test_edge_during_shutdown_is_ignored(void (*turn_off)(void))
{
    reset_env(0, false);
    CHECK(button_init() == 0);
    activate_button_work();
    run_button_until(1000);
    CHECK(atomic_get(&button_edge_armed) == 1);

    during_shutdown = tap_during_shutdown;
    shutdown_edges = 0;
    turn_off();
    CHECK(shutdown_edges == 1);

    /* System OFF was not entered: the next press must work again. */
    CHECK(atomic_get(&shutting_down) == 0);
    CHECK(!button_work.scheduled);
    int64_t t = z_stub_now_ms;
    edge(t + 100, 1);
    CHECK(button_work.scheduled);
    CHECK(button_work.due_ms == t + 100 + BUTTON_DEBOUNCE_MS);
    edge(t + 200, 0);
    run_button_until(t + 2000);
    CHECK(notify_count == 1);
    CHECK(last_notify_code == SINGLE_TAP);
    CHECK(test_conn.refs == 0);
}

int main(void)
{
    test_edge_starts_sampling_and_idle_is_quiet();
    test_edge_during_shutdown_is_ignored(turnoff_all);
    test_edge_during_shutdown_is_ignored(turnoff_critical);
    test_init_states_pressed_vs_released();
    test_jammed_boot_hold_then_release_and_gestures(false);
    test_jammed_boot_hold_then_release_and_gestures(true);
    test_released_at_boot_long_press_works_immediately();
    puts("button.c boot-held init, jammed hold (off/on charger), release and post-release gestures passed");
    return 0;
}
