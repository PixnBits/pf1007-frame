#ifndef PF_APP_H
#define PF_APP_H

/* Landscape first-boot flow. Screenshots do not use this. */
void pf_app_init(const char *config_dir);
void pf_app_render(void);
/* Call from the main loop. Redraws when an input asked for it. */
void pf_app_idle(void);
/* action: 1 short press, 2 long press (SPEC §13.1). */
void pf_app_power(int action);

#endif
