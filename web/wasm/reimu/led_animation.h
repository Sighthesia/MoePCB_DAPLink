#ifndef REIMU_LED_ANIMATION_H
#define REIMU_LED_ANIMATION_H

/* The caller must initialize WS2812 GPIO before this function. It renders and
 * sends the initial frame; the service function is safe to call repeatedly
 * from a cooperative main loop. */
void LED_Animation_Init(void);
void LED_Animation_Service(void);

#endif
