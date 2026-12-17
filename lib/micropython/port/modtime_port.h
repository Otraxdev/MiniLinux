// Port part of the `time` module (included by extmod/modtime.c).
#include "py/obj.h"
#include "shared/timeutils/timeutils.h"
#include "port/mlpy.h"

static mp_obj_t mp_time_time_get(void) {
    uint64_t ns = mlpy_host_time_ns();
    #if MICROPY_PY_BUILTINS_FLOAT
    return mp_obj_new_float((mp_float_t)ns / 1e9);
    #else
    return mp_obj_new_int_from_ull(ns / 1000000000ULL);
    #endif
}

static void mp_time_localtime_get(timeutils_struct_time_t *tm) {
    timeutils_seconds_since_epoch_to_struct_time(mlpy_host_time_ns() / 1000000000ULL, tm);
}
