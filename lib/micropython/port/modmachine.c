// The `machine` module for MiniLinux: a subset of MicroPython's usual API.
//   Pin(id, mode=Pin.IN, pull=None, *, value=None)  .value([x]) .on() .off() .toggle() pin()
//   PWM(pin, freq=1000, duty_u16=0)  .freq([f]) .duty_u16([d]) .deinit()
//   ADC(pin)  .read_u16() .read_uv()
//   led(on) / led(r, g, b)   the board's RGB LED (MiniLinux extra)
//   reset() freq() unique_id() idle()
// The board work is done by the mlpy_host_* functions in python.cpp, which also
// refuse pins the board needs (flash, serial console, USB).
#include <string.h>

#include "py/mphal.h"
#include "py/runtime.h"
#include "port/mlpy.h"

static void check(const char *err) {
    if (err) {
        mp_raise_ValueError(err);
    }
}

static mp_int_t pin_number(mp_obj_t obj);

// ---------------------------------------------------------------------------
// Pin

enum { PIN_IN = 1, PIN_OUT = 3, PIN_OPEN_DRAIN = 7, PIN_PULL_UP = 1, PIN_PULL_DOWN = 2 };

typedef struct {
    mp_obj_base_t base;
    mp_int_t id;
    mp_int_t mode;
} machine_pin_obj_t;

extern const mp_obj_type_t machine_pin_type;

static void pin_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    machine_pin_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "Pin(%d)", (int)self->id);
}

static void pin_init(machine_pin_obj_t *self, size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_mode, ARG_pull, ARG_value };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_mode, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_pull, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_value, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed), allowed, args);
    mp_int_t mode = args[ARG_mode].u_obj == mp_const_none ? PIN_IN : mp_obj_get_int(args[ARG_mode].u_obj);
    mp_int_t pull = args[ARG_pull].u_obj == mp_const_none ? 0 : mp_obj_get_int(args[ARG_pull].u_obj);
    if (mode != PIN_IN && mode != PIN_OUT && mode != PIN_OPEN_DRAIN) {
        mp_raise_ValueError(MP_ERROR_TEXT("mode must be Pin.IN, Pin.OUT or Pin.OPEN_DRAIN"));
    }
    check(mlpy_host_pin_unavailable(self->id, mode != PIN_IN));
    if (args[ARG_value].u_obj != mp_const_none && mode != PIN_IN) {
        mlpy_host_pin_write(self->id, mp_obj_is_true(args[ARG_value].u_obj));
    }
    mlpy_host_pin_mode(self->id, mode == PIN_IN ? 0 : mode == PIN_OUT ? 1 : 2, (int)pull);
    if (args[ARG_value].u_obj != mp_const_none && mode != PIN_IN) {
        mlpy_host_pin_write(self->id, mp_obj_is_true(args[ARG_value].u_obj));
    }
    self->mode = mode;
}

static mp_obj_t pin_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, MP_OBJ_FUN_ARGS_MAX, true);
    machine_pin_obj_t *self = mp_obj_malloc(machine_pin_obj_t, &machine_pin_type);
    self->id = pin_number(args[0]);
    mp_map_t kw_args;
    mp_map_init_fixed_table(&kw_args, n_kw, args + n_args);
    pin_init(self, n_args - 1, args + 1, &kw_args);
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t pin_init_method(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    pin_init(MP_OBJ_TO_PTR(args[0]), n_args - 1, args + 1, kw_args);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(pin_init_obj, 1, pin_init_method);

static mp_obj_t pin_value(size_t n_args, const mp_obj_t *args) {
    machine_pin_obj_t *self = MP_OBJ_TO_PTR(args[0]);
    if (n_args == 1) {
        return MP_OBJ_NEW_SMALL_INT(mlpy_host_pin_read(self->id));
    }
    if (self->mode == PIN_IN) {
        mp_raise_ValueError(MP_ERROR_TEXT("pin is an input: use Pin(n, Pin.OUT) to set it"));
    }
    mlpy_host_pin_write(self->id, mp_obj_is_true(args[1]));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(pin_value_obj, 1, 2, pin_value);

static mp_obj_t pin_call(mp_obj_t self_in, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 0, 1, false);
    mp_obj_t all[2] = { self_in, n_args ? args[0] : MP_OBJ_NULL };
    return pin_value(n_args + 1, all);
}

static mp_obj_t pin_set(mp_obj_t self_in, int v) {
    mp_obj_t args[2] = { self_in, MP_OBJ_NEW_SMALL_INT(v) };
    return pin_value(2, args);
}

static mp_obj_t pin_on(mp_obj_t self_in) {
    return pin_set(self_in, 1);
}
static MP_DEFINE_CONST_FUN_OBJ_1(pin_on_obj, pin_on);

static mp_obj_t pin_off(mp_obj_t self_in) {
    return pin_set(self_in, 0);
}
static MP_DEFINE_CONST_FUN_OBJ_1(pin_off_obj, pin_off);

static mp_obj_t pin_toggle(mp_obj_t self_in) {
    machine_pin_obj_t *self = MP_OBJ_TO_PTR(self_in);
    return pin_set(self_in, !mlpy_host_pin_read(self->id));
}
static MP_DEFINE_CONST_FUN_OBJ_1(pin_toggle_obj, pin_toggle);

static const mp_rom_map_elem_t pin_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_init), MP_ROM_PTR(&pin_init_obj) },
    { MP_ROM_QSTR(MP_QSTR_value), MP_ROM_PTR(&pin_value_obj) },
    { MP_ROM_QSTR(MP_QSTR_on), MP_ROM_PTR(&pin_on_obj) },
    { MP_ROM_QSTR(MP_QSTR_off), MP_ROM_PTR(&pin_off_obj) },
    { MP_ROM_QSTR(MP_QSTR_toggle), MP_ROM_PTR(&pin_toggle_obj) },
    { MP_ROM_QSTR(MP_QSTR_IN), MP_ROM_INT(PIN_IN) },
    { MP_ROM_QSTR(MP_QSTR_OUT), MP_ROM_INT(PIN_OUT) },
    { MP_ROM_QSTR(MP_QSTR_OPEN_DRAIN), MP_ROM_INT(PIN_OPEN_DRAIN) },
    { MP_ROM_QSTR(MP_QSTR_PULL_UP), MP_ROM_INT(PIN_PULL_UP) },
    { MP_ROM_QSTR(MP_QSTR_PULL_DOWN), MP_ROM_INT(PIN_PULL_DOWN) },
};
static MP_DEFINE_CONST_DICT(pin_locals_dict, pin_locals_table);

MP_DEFINE_CONST_OBJ_TYPE(
    machine_pin_type, MP_QSTR_Pin, MP_TYPE_FLAG_NONE,
    make_new, pin_make_new,
    print, pin_print,
    call, pin_call,
    locals_dict, &pin_locals_dict);

static mp_int_t pin_number(mp_obj_t obj) {
    if (mp_obj_is_type(obj, &machine_pin_type)) {
        return ((machine_pin_obj_t *)MP_OBJ_TO_PTR(obj))->id;
    }
    return mp_obj_get_int(obj);
}

// ---------------------------------------------------------------------------
// PWM

typedef struct {
    mp_obj_base_t base;
    mp_int_t pin;
    mp_int_t freq;
    mp_int_t duty;
    bool active;
} machine_pwm_obj_t;

extern const mp_obj_type_t machine_pwm_type;

static void pwm_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    machine_pwm_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "PWM(Pin(%d), freq=%d, duty_u16=%d)", (int)self->pin, (int)self->freq, (int)self->duty);
}

static mp_obj_t pwm_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args) {
    enum { ARG_pin, ARG_freq, ARG_duty_u16 };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_pin, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_freq, MP_ARG_INT, {.u_int = 1000} },
        { MP_QSTR_duty_u16, MP_ARG_INT, {.u_int = 0} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed), allowed, args);
    machine_pwm_obj_t *self = mp_obj_malloc(machine_pwm_obj_t, &machine_pwm_type);
    self->pin = pin_number(args[ARG_pin].u_obj);
    self->freq = args[ARG_freq].u_int;
    self->duty = args[ARG_duty_u16].u_int & 0xffff;
    check(mlpy_host_pin_unavailable(self->pin, true));
    check(mlpy_host_pwm_start(self->pin, self->freq));
    mlpy_host_pwm_duty(self->pin, self->duty);
    self->active = true;
    return MP_OBJ_FROM_PTR(self);
}

static machine_pwm_obj_t *pwm_active(mp_obj_t self_in) {
    machine_pwm_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (!self->active) {
        mp_raise_ValueError(MP_ERROR_TEXT("PWM was stopped with deinit()"));
    }
    return self;
}

static mp_obj_t pwm_freq(size_t n_args, const mp_obj_t *args) {
    machine_pwm_obj_t *self = pwm_active(args[0]);
    if (n_args == 1) {
        return MP_OBJ_NEW_SMALL_INT(self->freq);
    }
    mp_int_t f = mp_obj_get_int(args[1]);
    check(mlpy_host_pwm_start(self->pin, f));
    self->freq = f;
    mlpy_host_pwm_duty(self->pin, self->duty);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(pwm_freq_obj, 1, 2, pwm_freq);

static mp_obj_t pwm_duty_u16(size_t n_args, const mp_obj_t *args) {
    machine_pwm_obj_t *self = pwm_active(args[0]);
    if (n_args == 1) {
        return MP_OBJ_NEW_SMALL_INT(self->duty);
    }
    mp_int_t d = mp_obj_get_int(args[1]);
    if (d < 0 || d > 65535) {
        mp_raise_ValueError(MP_ERROR_TEXT("duty_u16 must be 0..65535"));
    }
    self->duty = d;
    mlpy_host_pwm_duty(self->pin, d);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(pwm_duty_u16_obj, 1, 2, pwm_duty_u16);

static mp_obj_t pwm_deinit(mp_obj_t self_in) {
    machine_pwm_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->active) {
        mlpy_host_pwm_stop(self->pin);
        self->active = false;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(pwm_deinit_obj, pwm_deinit);

static const mp_rom_map_elem_t pwm_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_freq), MP_ROM_PTR(&pwm_freq_obj) },
    { MP_ROM_QSTR(MP_QSTR_duty_u16), MP_ROM_PTR(&pwm_duty_u16_obj) },
    { MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&pwm_deinit_obj) },
};
static MP_DEFINE_CONST_DICT(pwm_locals_dict, pwm_locals_table);

MP_DEFINE_CONST_OBJ_TYPE(
    machine_pwm_type, MP_QSTR_PWM, MP_TYPE_FLAG_NONE,
    make_new, pwm_make_new,
    print, pwm_print,
    locals_dict, &pwm_locals_dict);

// ---------------------------------------------------------------------------
// ADC

typedef struct {
    mp_obj_base_t base;
    mp_int_t pin;
} machine_adc_obj_t;

extern const mp_obj_type_t machine_adc_type;

static void adc_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    machine_adc_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "ADC(Pin(%d))", (int)self->pin);
}

static mp_obj_t adc_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, 1, false);
    machine_adc_obj_t *self = mp_obj_malloc(machine_adc_obj_t, &machine_adc_type);
    self->pin = pin_number(args[0]);
    check(mlpy_host_pin_unavailable(self->pin, false));
    check(mlpy_host_adc_unavailable(self->pin));
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t adc_read_u16(mp_obj_t self_in) {
    machine_adc_obj_t *self = MP_OBJ_TO_PTR(self_in);
    int raw = mlpy_host_adc_read(self->pin);  // 12-bit
    return MP_OBJ_NEW_SMALL_INT((raw << 4) | (raw >> 8));
}
static MP_DEFINE_CONST_FUN_OBJ_1(adc_read_u16_obj, adc_read_u16);

static mp_obj_t adc_read_uv(mp_obj_t self_in) {
    machine_adc_obj_t *self = MP_OBJ_TO_PTR(self_in);
    return mp_obj_new_int(mlpy_host_adc_read_mv(self->pin) * 1000);
}
static MP_DEFINE_CONST_FUN_OBJ_1(adc_read_uv_obj, adc_read_uv);

static const mp_rom_map_elem_t adc_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_read_u16), MP_ROM_PTR(&adc_read_u16_obj) },
    { MP_ROM_QSTR(MP_QSTR_read_uv), MP_ROM_PTR(&adc_read_uv_obj) },
};
static MP_DEFINE_CONST_DICT(adc_locals_dict, adc_locals_table);

MP_DEFINE_CONST_OBJ_TYPE(
    machine_adc_type, MP_QSTR_ADC, MP_TYPE_FLAG_NONE,
    make_new, adc_make_new,
    print, adc_print,
    locals_dict, &adc_locals_dict);

// ---------------------------------------------------------------------------
// Module functions

static mp_obj_t machine_led(size_t n_args, const mp_obj_t *args) {
    int r, g, b;
    if (n_args == 1) {
        r = g = b = mp_obj_is_true(args[0]) ? 32 : 0;  // white, not blinding
    } else if (n_args == 3) {
        r = mp_obj_get_int(args[0]);
        g = mp_obj_get_int(args[1]);
        b = mp_obj_get_int(args[2]);
        if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) {
            mp_raise_ValueError(MP_ERROR_TEXT("colours are 0..255"));
        }
    } else {
        mp_raise_TypeError(MP_ERROR_TEXT("use led(True), led(False) or led(r, g, b)"));
    }
    check(mlpy_host_led(r, g, b));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(machine_led_obj, 1, 3, machine_led);

static mp_obj_t machine_reset(void) {
    mlpy_host_reset();
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(machine_reset_obj, machine_reset);

static mp_obj_t machine_freq(void) {
    return mp_obj_new_int_from_uint(mlpy_host_cpu_hz());
}
static MP_DEFINE_CONST_FUN_OBJ_0(machine_freq_obj, machine_freq);

static mp_obj_t machine_unique_id(void) {
    uint8_t id[6];
    mlpy_host_unique_id(id);
    return mp_obj_new_bytes(id, sizeof(id));
}
static MP_DEFINE_CONST_FUN_OBJ_0(machine_unique_id_obj, machine_unique_id);

static mp_obj_t machine_idle(void) {
    mlpy_poll();
    mlpy_host_delay_ms(1);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(machine_idle_obj, machine_idle);

static const mp_rom_map_elem_t machine_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_machine) },
    { MP_ROM_QSTR(MP_QSTR_Pin), MP_ROM_PTR(&machine_pin_type) },
    { MP_ROM_QSTR(MP_QSTR_PWM), MP_ROM_PTR(&machine_pwm_type) },
    { MP_ROM_QSTR(MP_QSTR_ADC), MP_ROM_PTR(&machine_adc_type) },
    { MP_ROM_QSTR(MP_QSTR_led), MP_ROM_PTR(&machine_led_obj) },
    { MP_ROM_QSTR(MP_QSTR_reset), MP_ROM_PTR(&machine_reset_obj) },
    { MP_ROM_QSTR(MP_QSTR_freq), MP_ROM_PTR(&machine_freq_obj) },
    { MP_ROM_QSTR(MP_QSTR_unique_id), MP_ROM_PTR(&machine_unique_id_obj) },
    { MP_ROM_QSTR(MP_QSTR_idle), MP_ROM_PTR(&machine_idle_obj) },
};
static MP_DEFINE_CONST_DICT(machine_globals, machine_globals_table);

const mp_obj_module_t mlpy_machine_module = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&machine_globals,
};

MP_REGISTER_MODULE(MP_QSTR_machine, mlpy_machine_module);
