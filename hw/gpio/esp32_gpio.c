/*
 * ESP32 GPIO emulation
 *
 * Copyright (c) 2019 Espressif Systems (Shanghai) Co. Ltd.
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
#include "hw/gpio/esp32_gpio.h"

#define ESP_GPIO_BANK_WIDTH 32
#define ESP_GPIO_PAD_DRIVER_BIT 2
#define ESP_GPIO_MATRIX_OUT_SEL_MASK 0x1ff

static uint64_t esp32_gpio_valid_mask(Esp32GpioState *s)
{
    return s->num_gpios >= 64 ? UINT64_MAX :
           (s->num_gpios ? (1ULL << s->num_gpios) - 1 : 0);
}

static void esp32_gpio_update_pins(Esp32GpioState *s)
{
    uint64_t valid = esp32_gpio_valid_mask(s);
    uint64_t levels = 0;

    for (int pin = 0; pin < s->num_gpios; pin++) {
        uint64_t bit = 1ULL << pin;
        uint32_t iomux = s->iomux_regs[pin];
        bool output_selected =
            (s->func_out_sel[pin] & ESP_GPIO_MATRIX_OUT_SEL_MASK) ==
                ESP_GPIO_MATRIX_GPIO_OUT &&
            (iomux & ESP_IOMUX_MCU_SEL_MASK) ==
                (ESP_IOMUX_MCU_SEL_GPIO << ESP_IOMUX_MCU_SEL_SHIFT);
        bool output_latch = (s->gpio_out & bit) != 0;
        bool open_drain = (s->pin_cfg[pin] &
                           (1u << ESP_GPIO_PAD_DRIVER_BIT)) != 0;
        bool soc_drive = output_selected && (s->gpio_enable & bit) &&
                         (!open_drain || !output_latch);
        bool soc_level = output_latch;
        bool external_drive = (s->gpio_pin_in_enable & bit) != 0;
        bool external_level = (s->gpio_pin_in & bit) != 0;
        bool pullup = (iomux & (1u << ESP_IOMUX_FUN_PU_BIT)) != 0;
        bool pulldown = (iomux & (1u << ESP_IOMUX_FUN_PD_BIT)) != 0;
        bool level = false;
        bool conflict = soc_drive && external_drive &&
                        (soc_level != external_level);

        if (conflict && !(s->gpio_pin_conflicts & bit)) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ESP32 GPIO%u: conflicting digital drivers; "
                          "resolving to low\n", pin);
        }
        if (conflict) {
            s->gpio_pin_conflicts |= bit;
        } else {
            s->gpio_pin_conflicts &= ~bit;
        }

        if (soc_drive && external_drive) {
            /* Conflicts are deterministic; low also models wired-AND buses. */
            level = soc_level && external_level;
        } else if (soc_drive) {
            level = soc_level;
        } else if (external_drive) {
            level = external_level;
        } else if (pulldown) {
            /* If both pulls are enabled, the documented tie-break is low. */
            level = false;
        } else if (pullup) {
            level = true;
        }

        if (level) {
            levels |= bit;
        }

        qemu_set_irq(s->pin_out[pin], output_selected && output_latch);
        qemu_set_irq(s->pin_out_enable[pin], soc_drive);
    }

    s->gpio_pin_level = levels & valid;
}

static void esp32_gpio_set_pin_in(void *opaque, int pin, int level)
{
    Esp32GpioState *s = ESP32_GPIO(opaque);
    uint64_t bit;

    if (pin < 0 || pin >= s->num_gpios) {
        return;
    }

    bit = 1ULL << pin;
    if (level > 0) {
        s->gpio_pin_in |= bit;
    } else {
        s->gpio_pin_in &= ~bit;
    }
    esp32_gpio_update_pins(s);
}

static void esp32_gpio_set_pin_in_enable(void *opaque, int pin, int level)
{
    Esp32GpioState *s = ESP32_GPIO(opaque);

    if (pin < 0 || pin >= s->num_gpios) {
        return;
    }

    if (level > 0) {
        s->gpio_pin_in_enable |= 1ULL << pin;
    } else {
        s->gpio_pin_in_enable &= ~(1ULL << pin);
    }
    esp32_gpio_update_pins(s);
}

static bool esp32_gpio_read_bank(Esp32GpioState *s, hwaddr addr,
                                 uint32_t *value)
{
    uint64_t mask = esp32_gpio_valid_mask(s);

    if (addr == s->out_off) {
        *value = s->gpio_out & UINT32_MAX;
    } else if (addr == s->out_w1ts_off || addr == s->out_w1tc_off) {
        *value = 0;
    } else if (addr == s->enable_off) {
        *value = s->gpio_enable & UINT32_MAX;
    } else if (addr == s->enable_w1ts_off || addr == s->enable_w1tc_off) {
        *value = 0;
    } else if (addr == s->in_off) {
        uint64_t input_enable = 0;
        for (int pin = 0; pin < MIN(s->num_gpios, ESP_GPIO_BANK_WIDTH); pin++) {
            if (s->iomux_regs[pin] & (1u << ESP_IOMUX_FUN_IE_BIT)) {
                input_enable |= 1ULL << pin;
            }
        }
        *value = s->gpio_pin_level & input_enable & UINT32_MAX;
    } else if (addr == s->out1_off) {
        *value = (s->gpio_out >> ESP_GPIO_BANK_WIDTH) & UINT32_MAX;
    } else if (addr == s->out1_w1ts_off || addr == s->out1_w1tc_off) {
        *value = 0;
    } else if (addr == s->enable1_off) {
        *value = (s->gpio_enable >> ESP_GPIO_BANK_WIDTH) & UINT32_MAX;
    } else if (addr == s->enable1_w1ts_off ||
               addr == s->enable1_w1tc_off) {
        *value = 0;
    } else if (addr == s->in1_off) {
        uint64_t input_enable = 0;
        for (int pin = ESP_GPIO_BANK_WIDTH; pin < s->num_gpios; pin++) {
            if (s->iomux_regs[pin] & (1u << ESP_IOMUX_FUN_IE_BIT)) {
                input_enable |= 1ULL << pin;
            }
        }
        *value = (s->gpio_pin_level & input_enable) >> ESP_GPIO_BANK_WIDTH;
        *value &= (mask >> ESP_GPIO_BANK_WIDTH);
    } else {
        return false;
    }

    return true;
}

static bool esp32_gpio_write_bank(Esp32GpioState *s, hwaddr addr,
                                  uint32_t value)
{
    uint64_t mask = esp32_gpio_valid_mask(s);

    if (addr == s->out_off) {
        s->gpio_out = (s->gpio_out & ~UINT32_MAX) | value;
    } else if (addr == s->out_w1ts_off) {
        s->gpio_out |= value;
    } else if (addr == s->out_w1tc_off) {
        s->gpio_out &= ~(uint64_t)value;
    } else if (addr == s->enable_off) {
        s->gpio_enable = (s->gpio_enable & ~UINT32_MAX) | value;
    } else if (addr == s->enable_w1ts_off) {
        s->gpio_enable |= value;
    } else if (addr == s->enable_w1tc_off) {
        s->gpio_enable &= ~(uint64_t)value;
    } else if (addr == s->out1_off) {
        s->gpio_out = (s->gpio_out & UINT32_MAX) |
                      ((uint64_t)value << ESP_GPIO_BANK_WIDTH);
    } else if (addr == s->out1_w1ts_off) {
        s->gpio_out |= (uint64_t)value << ESP_GPIO_BANK_WIDTH;
    } else if (addr == s->out1_w1tc_off) {
        s->gpio_out &= ~((uint64_t)value << ESP_GPIO_BANK_WIDTH);
    } else if (addr == s->enable1_off) {
        s->gpio_enable = (s->gpio_enable & UINT32_MAX) |
                         ((uint64_t)value << ESP_GPIO_BANK_WIDTH);
    } else if (addr == s->enable1_w1ts_off) {
        s->gpio_enable |= (uint64_t)value << ESP_GPIO_BANK_WIDTH;
    } else if (addr == s->enable1_w1tc_off) {
        s->gpio_enable &= ~((uint64_t)value << ESP_GPIO_BANK_WIDTH);
    } else {
        return false;
    }

    s->gpio_out &= mask;
    s->gpio_enable &= mask;
    esp32_gpio_update_pins(s);
    return true;
}

static uint64_t esp32_gpio_read(void *opaque, hwaddr addr, unsigned int size)
{
    Esp32GpioState *s = ESP32_GPIO(opaque);
    uint64_t r = 0;
    uint32_t bank_value;

    if (s->pin_model_enabled && addr != s->strap_offset &&
        esp32_gpio_read_bank(s, addr, &bank_value)) {
        return bank_value;
    }
    if (s->pin_model_enabled && s->pin_cfg_off &&
        addr >= s->pin_cfg_off &&
        (addr - s->pin_cfg_off) % 4 == 0 &&
        (addr - s->pin_cfg_off) / 4 < s->num_gpios) {
        r = s->pin_cfg[(addr - s->pin_cfg_off) / 4];
    } else if (s->pin_model_enabled && s->func_out_sel_off &&
               addr >= s->func_out_sel_off &&
               (addr - s->func_out_sel_off) % 4 == 0 &&
               (addr - s->func_out_sel_off) / 4 < s->num_gpios) {
        r = s->func_out_sel[(addr - s->func_out_sel_off) / 4];
    } else if (addr == s->strap_offset) {
        r = s->strap_mode;
    } else if (s->out_off && addr == s->out_off) {
        r = s->gpio_out;
    } else if (s->enable_off && addr == s->enable_off) {
        r = s->gpio_enable;
    } else if (s->in_off && addr == s->in_off) {
        /* Output-enabled pins loop back; undriven pins reflect pull-up state */
        r = (s->gpio_out & s->gpio_enable) |
            (s->gpio_pullup & ~s->gpio_enable);
    }

    return r;
}

static void esp32_gpio_write(void *opaque, hwaddr addr,
                       uint64_t value, unsigned int size)
{
    Esp32GpioState *s = ESP32_GPIO(opaque);

    if (s->pin_model_enabled && addr != s->strap_offset &&
        esp32_gpio_write_bank(s, addr, value)) {
        return;
    }
    if (s->pin_model_enabled && s->pin_cfg_off &&
        addr >= s->pin_cfg_off &&
        (addr - s->pin_cfg_off) % 4 == 0 &&
        (addr - s->pin_cfg_off) / 4 < s->num_gpios) {
        s->pin_cfg[(addr - s->pin_cfg_off) / 4] = value;
        esp32_gpio_update_pins(s);
        return;
    }
    if (s->pin_model_enabled && s->func_out_sel_off &&
        addr >= s->func_out_sel_off &&
        (addr - s->func_out_sel_off) % 4 == 0 &&
        (addr - s->func_out_sel_off) / 4 < s->num_gpios) {
        s->func_out_sel[(addr - s->func_out_sel_off) / 4] = value;
        esp32_gpio_update_pins(s);
        return;
    }

    if (s->out_off && addr == s->out_off) {
        s->gpio_out = value;
    } else if (s->out_w1ts_off && addr == s->out_w1ts_off) {
        s->gpio_out |= value;
    } else if (s->out_w1tc_off && addr == s->out_w1tc_off) {
        s->gpio_out &= ~value;
    } else if (s->enable_off && addr == s->enable_off) {
        s->gpio_enable = value;
    } else if (s->enable_w1ts_off && addr == s->enable_w1ts_off) {
        s->gpio_enable |= value;
    } else if (s->enable_w1tc_off && addr == s->enable_w1tc_off) {
        s->gpio_enable &= ~value;
    }
}

static const MemoryRegionOps gpio_ops = {
    .read =  esp32_gpio_read,
    .write = esp32_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static uint64_t esp32_iomux_read(void *opaque, hwaddr addr, unsigned int size)
{
    Esp32GpioState *s = ESP32_GPIO(opaque);
    int pin;

    if (s->pin_model_enabled) {
        if (addr < 4 || (addr - 4) % 4) {
            return 0;
        }
        pin = (addr - 4) / 4;
    } else {
        pin = addr / 4;
    }
    if (pin >= 0 && pin < s->num_gpios) {
        return s->iomux_regs[pin];
    }
    return 0;
}

static void esp32_iomux_write(void *opaque, hwaddr addr,
                              uint64_t value, unsigned int size)
{
    Esp32GpioState *s = ESP32_GPIO(opaque);
    int pin;

    if (s->pin_model_enabled) {
        if (addr < 4 || (addr - 4) % 4) {
            return;
        }
        pin = (addr - 4) / 4;
    } else {
        pin = addr / 4;
    }
    if (pin >= 0 && pin < s->num_gpios) {
        s->iomux_regs[pin] = value;
        if (s->pin_model_enabled) {
            esp32_gpio_update_pins(s);
        } else {
            if (value & (1u << ESP_IOMUX_FUN_PU_BIT)) {
                s->gpio_pullup |= 1ULL << pin;
            } else {
                s->gpio_pullup &= ~(1ULL << pin);
            }
        }
    }
}

static const MemoryRegionOps iomux_ops = {
    .read  = esp32_iomux_read,
    .write = esp32_iomux_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32_gpio_reset_hold(Object *obj, ResetType type)
{
}

static void esp32_gpio_realize(DeviceState *dev, Error **errp)
{
    Esp32GpioState *s = ESP32_GPIO(dev);

    if (s->pin_model_enabled) {
        qdev_init_gpio_in_named(dev, esp32_gpio_set_pin_in, "pin-in",
                                s->num_gpios);
        qdev_init_gpio_in_named(dev, esp32_gpio_set_pin_in_enable,
                                "pin-in-enable", s->num_gpios);
        qdev_init_gpio_out_named(dev, s->pin_out, "pin-out", s->num_gpios);
        qdev_init_gpio_out_named(dev, s->pin_out_enable, "pin-out-enable",
                                 s->num_gpios);
    }
}

static void esp32_gpio_init(Object *obj)
{
    Esp32GpioState *s = ESP32_GPIO(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    /* Set the default value for the strap_mode property */
    object_property_set_int(obj, "strap_mode", ESP32_STRAP_MODE_FLASH_BOOT, &error_fatal);
    s->strap_offset = A_GPIO_STRAP;

    memory_region_init_io(&s->iomem, obj, &gpio_ops, s,
                          TYPE_ESP32_GPIO, 0x1000);
    sysbus_init_mmio(sbd, &s->iomem);

    memory_region_init_io(&s->iomux, obj, &iomux_ops, s,
                          TYPE_ESP32_GPIO ".iomux", 0x200);
    sysbus_init_mmio(sbd, &s->iomux);

    sysbus_init_irq(sbd, &s->irq);
}

static Property esp32_gpio_properties[] = {
    /* The strap_mode needs to be explicitly set in the instance init, thus, set
     * the default value to 0. */
    DEFINE_PROP_UINT32("strap_mode", Esp32GpioState, strap_mode, 0),
    DEFINE_PROP_END_OF_LIST(),
};

static void esp32_gpio_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.hold = esp32_gpio_reset_hold;
    dc->realize = esp32_gpio_realize;
    device_class_set_props(dc, esp32_gpio_properties);
}

static const TypeInfo esp32_gpio_info = {
    .name = TYPE_ESP32_GPIO,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp32GpioState),
    .instance_init = esp32_gpio_init,
    .class_init = esp32_gpio_class_init,
    .class_size = sizeof(Esp32GpioClass),
};

static void esp32_gpio_register_types(void)
{
    type_register_static(&esp32_gpio_info);
}

type_init(esp32_gpio_register_types)
