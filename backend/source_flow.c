#include "source_flow.h"

#include "backend.h"

const char *pf_source_add_screen(void) {
    return "06a-synology-form";
}

const char *pf_source_outcome_screen(int result) {
    switch (result) {
    case BE_LINK_OK:
        return "06s-synology-added";
    case BE_LINK_SELFSIGNED:
        return "06f-certificate-invalid";
    case BE_LINK_BAD_PASSWORD:
        return "06aw-synology-wrong-password";
    case BE_LINK_INVALID:
        return "06x-link-expired";
    case BE_LINK_UNREACHABLE:
        return "06e-source-unreachable";
    case BE_LINK_CLOCK:
        return "06tm-clock-closed";
    case BE_LINK_RELAY:
        return "06r-relay-down";
    case BE_LINK_CERT:
        return "06f-certificate-invalid";
    case BE_LINK_NO_WIFI:
        return "06w-no-wifi";
    case BE_LINK_NOT_SHARE:
    case BE_LINK_UNSUPPORTED:
    default:
        return "06av-synology-link-invalid";
    }
}

const char *pf_source_remove_screen(int n) {
    return n <= 1 ? "07l-remove-last-source" : "07c-remove-confirm";
}

const char *pf_source_after_remove(int n, int settings) {
    if (n <= 0) return "05e-sources-empty";
    if (settings) return "05s-settings-photo-sources";
    return "05-sources";
}

const char *pf_source_list_screen(int settings, int any_syncing) {
    if (settings && any_syncing) return "05y-settings-sources-syncing";
    if (settings) return "05s-settings-photo-sources";
    return "05-sources";
}

const char *pf_source_detail_screen(int sync) {
    if (sync == BE_SYNC_SYNCING) return "07y-source-detail-syncing";
    if (sync == BE_SYNC_FULL) return "07z-source-storage-full";
    return "07-source-detail";
}
