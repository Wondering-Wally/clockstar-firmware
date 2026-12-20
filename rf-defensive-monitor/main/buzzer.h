#pragma once

#include <stdbool.h>
#include <stdint.h>

void buzzer_init(void);
void buzzer_set_muted(bool muted);
bool buzzer_is_muted(void);
void buzzer_beep(uint32_t freq_hz, uint32_t duration_ms);
void buzzer_alert_chirp(void);
