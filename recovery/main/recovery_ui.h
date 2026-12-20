#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void recovery_ui_init(void);
void recovery_ui_render(const char *title, const char *status,
                        const char *detail, int percent);

#ifdef __cplusplus
}
#endif
