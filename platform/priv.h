#ifndef PF_PRIV_H
#define PF_PRIV_H

/* Unprivileged request. The Frame root daemon performs it.
   Files are under $PF_RUN_DIR (default /run/pf1007), same variable as the ready file.
   The UI does not create that directory and does not listen for a reply. */

typedef enum {
    PF_PRIV_REBOOT = 0,
    PF_PRIV_POWEROFF = 1,
    PF_PRIV_ROLLBACK = 2
} pf_priv_verb_t;

/* NULL or empty clears the override and uses $PF_RUN_DIR again. */
void pf_priv_set_dir(const char *dir);
const char *pf_priv_dir(void);
/* ms < 0 restores 5000. 0 checks once and does not wait. */
void pf_priv_set_timeout_ms(int ms);
const char *pf_priv_verb_name(pf_priv_verb_t verb);

/* After the request file is durable, before the ack wait. Tests write priv-ack here. */
typedef void (*pf_priv_hook_fn)(unsigned id, const char *verb, const char *slot, void *ud);
void pf_priv_test_hook(pf_priv_hook_fn fn, void *ud);

/* 0 when priv-ack has this id and result=ok.
   -1 if the directory is missing, the write fails, the ack is a failure, or the wait ends.
   slot is used only for PF_PRIV_ROLLBACK. */
int pf_priv_request(pf_priv_verb_t verb, const char *slot);
unsigned pf_priv_last_id(void);

#endif
