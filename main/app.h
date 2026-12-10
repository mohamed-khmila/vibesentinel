/**
 * @file app.h
 * @brief Hooks the command handler uses to reach the application.
 */
#pragma once

#include "vs/siggen.h"

/** Demo mode only: change the simulated machine's fault and severity. */
void app_set_demo_fault(vs_fault_t fault, float severity);
/** Restart commissioning, e.g. after a bearing replacement. */
void app_request_recommission(void);
