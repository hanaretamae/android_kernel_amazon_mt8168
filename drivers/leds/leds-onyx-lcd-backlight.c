// SPDX-License-Identifier: GPL-2.0
/*
 * The stock lights HAL of the Amazon Fire HD 8 Plus (onyx, Fire OS 7,
 * Android 9) sets the panel brightness through the LED
 * /sys/class/leds/lcd-backlight (MediaTek's leds driver, 0 to 255), and
 * reports no backlight to Android without it. Mainline drives the panel
 * backlight as the backlight device mt6370-backlight instead: offer the LED
 * the HAL looks for, and pass its value on, scaled to the backlight's range.
 */
#include <linux/backlight.h>
#include <linux/leds.h>
#include <linux/math.h>
#include <linux/module.h>

static char *backlight = "mt6370-backlight";
module_param(backlight, charp, 0444);
MODULE_PARM_DESC(backlight, "backlight device to drive");

static struct backlight_device *bd;

static int onyx_lcd_set(struct led_classdev *cdev, enum led_brightness value)
{
	unsigned long level = DIV_ROUND_CLOSEST((unsigned long)value *
					       bd->props.max_brightness,
					       cdev->max_brightness);

	return backlight_device_set_brightness(bd, level);
}

static struct led_classdev onyx_lcd = {
	.name = "lcd-backlight",
	.max_brightness = LED_FULL,
	.brightness_set_blocking = onyx_lcd_set,
};

static int __init onyx_lcd_init(void)
{
	int ret;

	bd = backlight_device_get_by_name(backlight);
	if (!bd)
		return -ENODEV;
	if (bd->props.max_brightness > 0)
		onyx_lcd.brightness = DIV_ROUND_CLOSEST(bd->props.brightness * LED_FULL,
							bd->props.max_brightness);
	ret = led_classdev_register(NULL, &onyx_lcd);
	if (ret)
		put_device(&bd->dev);
	return ret;
}
module_init(onyx_lcd_init);

static void __exit onyx_lcd_exit(void)
{
	led_classdev_unregister(&onyx_lcd);
	put_device(&bd->dev);
}
module_exit(onyx_lcd_exit);

MODULE_DESCRIPTION("lcd-backlight LED over a backlight device, for the onyx lights HAL");
MODULE_LICENSE("GPL");
