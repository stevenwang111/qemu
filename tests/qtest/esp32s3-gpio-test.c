/*
 * ESP32-S3 GPIO pin model QTests.
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define GPIO_BASE       0x60004000
#define IOMUX_BASE      0x60009000
#define ESP32_GPIO_BASE 0x3ff44000

#define GPIO_OUT        0x04
#define GPIO_OUT_W1TS   0x08
#define GPIO_OUT_W1TC   0x0c
#define GPIO_OUT1       0x10
#define GPIO_OUT1_W1TS  0x14
#define GPIO_OUT1_W1TC  0x18
#define GPIO_ENABLE     0x20
#define GPIO_ENABLE_W1TS 0x24
#define GPIO_ENABLE_W1TC 0x28
#define GPIO_ENABLE1    0x2c
#define GPIO_ENABLE1_W1TS 0x30
#define GPIO_ENABLE1_W1TC 0x34
#define GPIO_STRAP      0x38
#define GPIO_IN         0x3c
#define GPIO_IN1        0x40
#define GPIO_PIN_CFG    0x74
#define GPIO_FUNC_OUT_SEL 0x554

#define IOMUX_GPIO0     0x04
#define IOMUX_MCU_SEL_GPIO (1u << 12)
#define IOMUX_FUN_PD    (1u << 7)
#define IOMUX_FUN_PU    (1u << 8)
#define IOMUX_FUN_IE    (1u << 9)
#define GPIO_PAD_DRIVER (1u << 2)
#define GPIO_MATRIX_OUT 256

#define GPIO_QOM_PATH "/machine/soc/gpio"

static void set_iomux(QTestState *qts, unsigned int pin, uint32_t value)
{
    qtest_writel(qts, IOMUX_BASE + IOMUX_GPIO0 + pin * 4, value);
}

static void set_matrix_gpio_output(QTestState *qts, unsigned int pin)
{
    qtest_writel(qts, GPIO_BASE + GPIO_FUNC_OUT_SEL + pin * 4,
                 GPIO_MATRIX_OUT);
}

static void test_registers_and_outputs(void)
{
    QTestState *qts = qtest_init("-machine esp32s3");

    qtest_irq_intercept_out_named(qts, GPIO_QOM_PATH, "pin-out");

    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_FUNC_OUT_SEL), ==,
                    GPIO_MATRIX_OUT);
    set_iomux(qts, 0, IOMUX_MCU_SEL_GPIO);
    set_iomux(qts, 32, IOMUX_MCU_SEL_GPIO);
    set_iomux(qts, 48, IOMUX_MCU_SEL_GPIO);
    set_matrix_gpio_output(qts, 0);
    set_matrix_gpio_output(qts, 32);
    set_matrix_gpio_output(qts, 48);

    /* Low bank output latch and write-one-to-set/clear behavior. */
    qtest_writel(qts, GPIO_BASE + GPIO_OUT, 1);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_ENABLE), ==, 1);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT, 0);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE, 0);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TS, 1);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TS, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_ENABLE), ==, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TS, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + 0x50), ==, 0);
    qtest_writel(qts, GPIO_BASE + 0x50, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT), ==, 1);

    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TC, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TC, 1);

    /* GPIO32 and GPIO48 are bits 0 and 16 in the upper register bank. */
    qtest_writel(qts, GPIO_BASE + GPIO_OUT1, 0x10001);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1, 0x10001);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT1), ==, 0x10001);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_ENABLE1), ==, 0x10001);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT1, 0);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1, 0);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT1_W1TS, 0xffffffff);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1_W1TS, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT1), ==, 0x1ffff);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_ENABLE1), ==, 0x1ffff);
    g_assert_true(qtest_get_irq(qts, 32));
    g_assert_true(qtest_get_irq(qts, 48));

    qtest_writel(qts, GPIO_BASE + GPIO_OUT1_W1TC, 1u << 16);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1_W1TC, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT1), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_ENABLE1), ==, 0xffff);
    g_assert_false(qtest_get_irq(qts, 48));

    /* GPIO49 has no pad, config register, or matrix route. */
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_PIN_CFG + 49 * 4),
                    ==, 0);
    qtest_writel(qts, GPIO_BASE + GPIO_PIN_CFG + 49 * 4, GPIO_PAD_DRIVER);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_FUNC_OUT_SEL + 49 * 4),
                    ==, 0);
    qtest_writel(qts, GPIO_BASE + GPIO_FUNC_OUT_SEL + 49 * 4,
                 GPIO_MATRIX_OUT);
    g_assert_cmphex(qtest_readl(qts, IOMUX_BASE + IOMUX_GPIO0 + 49 * 4),
                    ==, 0);
    set_iomux(qts, 48, IOMUX_MCU_SEL_GPIO);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_OUT1), ==, 0xffff);

    /* A non-GPIO matrix selector must not look like a GPIO pad drive. */
    qtest_writel(qts, GPIO_BASE + GPIO_FUNC_OUT_SEL + 32 * 4, 7);
    g_assert_false(qtest_get_irq(qts, 32));
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1_W1TC, 1);

    /* Open drain drives low, then releases when the latch is set high. */
    set_iomux(qts, 0, IOMUX_MCU_SEL_GPIO | IOMUX_FUN_IE | IOMUX_FUN_PU);
    qtest_writel(qts, GPIO_BASE + GPIO_PIN_CFG, GPIO_PAD_DRIVER);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TS, 1);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TC, 1);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TS, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN) & 1, ==, 1);

    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TC, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_STRAP), ==, 4);
    qtest_quit(qts);
}

static void test_pin_output_enable(void)
{
    QTestState *qts = qtest_init("-machine esp32s3");

    qtest_irq_intercept_out_named(qts, GPIO_QOM_PATH, "pin-out-enable");
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_FUNC_OUT_SEL + 32 * 4),
                    ==, GPIO_MATRIX_OUT);
    set_iomux(qts, 0, IOMUX_MCU_SEL_GPIO);
    set_iomux(qts, 32, IOMUX_MCU_SEL_GPIO);
    set_iomux(qts, 48, IOMUX_MCU_SEL_GPIO);
    set_matrix_gpio_output(qts, 0);
    set_matrix_gpio_output(qts, 32);
    set_matrix_gpio_output(qts, 48);

    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TS, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TC, 1);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1_W1TS, 1);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1_W1TS, 1u << 16);
    g_assert_true(qtest_get_irq(qts, 32));
    g_assert_true(qtest_get_irq(qts, 48));
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE1_W1TC, 1u << 16);
    g_assert_false(qtest_get_irq(qts, 48));

    /* A non-GPIO matrix route disables the pad drive despite GPIO_ENABLE. */
    qtest_writel(qts, GPIO_BASE + GPIO_FUNC_OUT_SEL + 32 * 4, 7);
    g_assert_false(qtest_get_irq(qts, 32));

    /* Open-drain high is released; low remains actively driven. */
    qtest_writel(qts, GPIO_BASE + GPIO_PIN_CFG, GPIO_PAD_DRIVER);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TC, 1);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TS, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TS, 1);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_quit(qts);
}

static void test_external_input_and_bias(void)
{
    QTestState *qts = qtest_init("-machine esp32s3");
    const uint32_t input_iomux = IOMUX_MCU_SEL_GPIO | IOMUX_FUN_IE;

    set_iomux(qts, 1, input_iomux);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN) & (1u << 1), ==, 0);
    set_iomux(qts, 0, input_iomux);
    set_iomux(qts, 48, input_iomux);

    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in", 0, 1);
    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in-enable", 0, 1);
    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in", 48, 1);
    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in-enable", 48, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN1), ==, 1u << 16);

    /* Releasing the external driver exposes the configured pull-up/down. */
    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in-enable", 0, 0);
    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in-enable", 48, 0);
    set_iomux(qts, 0, input_iomux | IOMUX_FUN_PU);
    set_iomux(qts, 48, input_iomux | IOMUX_FUN_PU);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN1), ==, 1u << 16);

    set_iomux(qts, 0, input_iomux | IOMUX_FUN_PD);
    set_iomux(qts, 48, input_iomux | IOMUX_FUN_PD);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN1), ==, 0);

    /* FUN_IE masks input reads without dropping external pin state. */
    set_iomux(qts, 0, IOMUX_MCU_SEL_GPIO | IOMUX_FUN_PU);
    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in", 0, 1);
    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in-enable", 0, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN) & 1, ==, 0);
    set_iomux(qts, 0, input_iomux);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN) & 1, ==, 1);

    /* Conflicting push-pull values resolve deterministically to low. */
    set_matrix_gpio_output(qts, 0);
    qtest_writel(qts, GPIO_BASE + GPIO_OUT_W1TC, 1);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TS, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN) & 1, ==, 0);
    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in", 0, 0);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN) & 1, ==, 0);
    qtest_writel(qts, GPIO_BASE + GPIO_ENABLE_W1TC, 1);
    qtest_set_irq_in(qts, GPIO_QOM_PATH, "pin-in", 0, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO_BASE + GPIO_IN) & 1, ==, 1);

    qtest_quit(qts);
}

static void test_classic_esp32_gpio_basic_registers(void)
{
    QTestState *qts = qtest_init("-machine esp32");
    uint32_t pin_mask = 1u << 2;

    g_assert_cmphex(qtest_readl(qts, ESP32_GPIO_BASE + GPIO_STRAP), ==,
                    0x12);
    qtest_writel(qts, ESP32_GPIO_BASE + GPIO_OUT, pin_mask);
    qtest_writel(qts, ESP32_GPIO_BASE + GPIO_ENABLE, pin_mask);
    g_assert_cmphex(qtest_readl(qts, ESP32_GPIO_BASE + GPIO_OUT), ==,
                    pin_mask);
    g_assert_cmphex(qtest_readl(qts, ESP32_GPIO_BASE + GPIO_ENABLE), ==,
                    pin_mask);
    g_assert_cmphex(qtest_readl(qts, ESP32_GPIO_BASE + GPIO_IN), ==,
                    pin_mask);

    qtest_writel(qts, ESP32_GPIO_BASE + GPIO_OUT_W1TC, pin_mask);
    g_assert_cmphex(qtest_readl(qts, ESP32_GPIO_BASE + GPIO_OUT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ESP32_GPIO_BASE + GPIO_IN), ==, 0);

    qtest_writel(qts, ESP32_GPIO_BASE + GPIO_OUT_W1TS, pin_mask);
    qtest_writel(qts, ESP32_GPIO_BASE + GPIO_ENABLE_W1TS, pin_mask);
    g_assert_cmphex(qtest_readl(qts, ESP32_GPIO_BASE + GPIO_OUT), ==,
                    pin_mask);
    g_assert_cmphex(qtest_readl(qts, ESP32_GPIO_BASE + GPIO_IN), ==,
                    pin_mask);
    qtest_writel(qts, ESP32_GPIO_BASE + GPIO_ENABLE_W1TC, pin_mask);
    g_assert_cmphex(qtest_readl(qts, ESP32_GPIO_BASE + GPIO_IN), ==, 0);

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/esp32s3/gpio/registers-outputs",
                   test_registers_and_outputs);
    qtest_add_func("/esp32s3/gpio/pin-output-enable",
                   test_pin_output_enable);
    qtest_add_func("/esp32s3/gpio/external-input-bias",
                   test_external_input_and_bias);
    qtest_add_func("/esp32/classic-gpio/basic-registers",
                   test_classic_esp32_gpio_basic_registers);
    return g_test_run();
}
