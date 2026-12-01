/*
 * ESP32-S3 GPIO emulation
 *
 * Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 or
 * (at your option) any later version.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/hw.h"
#include "hw/sysbus.h"
#include "hw/registerfields.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/gpio/esp32s3_gpio.h"


static void esp32s3_gpio_init(Object *obj)
{
    Esp32GpioState *s = ESP32_GPIO(obj);

    /* Set the default value for the property */
    object_property_set_int(obj, "strap_mode", ESP32S3_STRAP_MODE_FLASH_BOOT, &error_fatal);

    s->strap_offset = 0x38;
    s->num_gpios = 49;
    s->pin_model_enabled = true;

    /* GPIO0-31 */
    s->out_off = 0x04;
    s->out_w1ts_off = 0x08;
    s->out_w1tc_off = 0x0c;
    s->enable_off = 0x20;
    s->enable_w1ts_off = 0x24;
    s->enable_w1tc_off = 0x28;
    s->in_off = 0x3c;

    /* GPIO32-48 */
    s->out1_off = 0x10;
    s->out1_w1ts_off = 0x14;
    s->out1_w1tc_off = 0x18;
    s->enable1_off = 0x2c;
    s->enable1_w1ts_off = 0x30;
    s->enable1_w1tc_off = 0x34;
    s->in1_off = 0x40;

    s->pin_cfg_off = 0x74;
    s->func_out_sel_off = 0x554;
    for (int pin = 0; pin < s->num_gpios; pin++) {
        /* GPIO_FUNCn_OUT_SEL_CFG reset value selects the GPIO output signal. */
        s->func_out_sel[pin] = ESP_GPIO_MATRIX_GPIO_OUT;
    }
}

/* If we need to override any function from the parent (reset, realize, ...), it shall be done
 * in this class_init function */
static void esp32s3_gpio_class_init(ObjectClass *klass, void *data)
{
}

static const TypeInfo esp32s3_gpio_info = {
    .name = TYPE_ESP32S3_GPIO,
    .parent = TYPE_ESP32_GPIO,
    .instance_size = sizeof(ESP32S3GPIOState),
    .instance_init = esp32s3_gpio_init,
    .class_init = esp32s3_gpio_class_init,
    .class_size = sizeof(ESP32S3GPIOClass),
};

static void esp32s3_gpio_register_types(void)
{
    type_register_static(&esp32s3_gpio_info);
}

type_init(esp32s3_gpio_register_types)
