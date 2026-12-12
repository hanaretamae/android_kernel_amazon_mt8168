// SPDX-License-Identifier: GPL-2.0
/*
 * onyx 6.18: the STP-over-UART line discipline (stp_uart.c) serves combo
 * chips on a UART. MT8168's connsys is on the SoC and talks over BTIF, and
 * the 4.14 kernel's ldisc API stp_uart.c uses is gone, so it is not built:
 * this keeps its two entry points that common_drv_init.c/wmt_dev.c call.
 */
#include <linux/module.h>

int mtk_wcn_stp_uart_drv_init(void);
void mtk_wcn_stp_uart_drv_exit(void);

int mtk_wcn_stp_uart_drv_init(void)
{
	return 0;
}
EXPORT_SYMBOL(mtk_wcn_stp_uart_drv_init);

void mtk_wcn_stp_uart_drv_exit(void)
{

}
EXPORT_SYMBOL(mtk_wcn_stp_uart_drv_exit);
