#pragma once
#define SystemCoreClock 96000000U
static struct { unsigned CTLR, SR, CNT, CMP; } simulated_tick;
#define SysTick (&simulated_tick)
