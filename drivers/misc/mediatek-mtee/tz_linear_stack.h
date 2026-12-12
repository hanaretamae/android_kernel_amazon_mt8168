/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MTEE_LINEAR_STACK_H
#define MTEE_LINEAR_STACK_H
int mtee_call_on_linear_stack(void (*function)(void *), void *argument);
int mtee_linear_stack_selftest(void);
#endif
