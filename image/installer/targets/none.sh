# shellcheck shell=sh
# Dev/test target: skip the install question.

target_describe() {
    printf 'question=\n'
    printf 'risk=\n'
}

target_preflight() {
    return 0
}

# mutation-anchor: install-stub-write
target_apply() {
    return 0
}
# mutation-anchor: install-stub-write-end

target_verify() {
    return 0
}

target_resume() {
    return 0
}

target_error_screen() {
    printf 'none\n'
}
