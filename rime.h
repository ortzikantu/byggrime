#ifndef BYGGRIME_RIME_H
#define BYGGRIME_RIME_H

#include <stdbool.h>
#include <string.h>

#include <rime_api.h>

/* Thin wrappers around the minimal librime API used by byggrime. */

static inline RimeApi *rg_api(void) { return rime_get_api(); }

static inline RimeSessionId rg_create_session(RimeApi *api) {
    return api->create_session();
}

static inline bool rg_process_key(RimeApi *api, RimeSessionId session,
                                  int keysym, int mask) {
    return api->process_key(session, keysym, mask) != False;
}

static inline void rg_deploy(RimeApi *api) {
    api->start_maintenance(False);
    api->join_maintenance_thread();
}

static inline bool rg_select_schema(RimeApi *api, RimeSessionId session,
                                    const char *schema_id) {
    return api->select_schema(session, schema_id) != False;
}

static inline void rg_set_option(RimeApi *api, RimeSessionId session,
                                 const char *name, bool value) {
    api->set_option(session, name, value ? True : False);
}

static inline bool rg_get_commit(RimeApi *api, RimeSessionId session,
                                 RimeCommit *commit) {
    memset(commit, 0, sizeof(*commit));
    RIME_STRUCT_INIT(RimeCommit, *commit);
    return api->get_commit(session, commit) != False;
}
static inline void rg_free_commit(RimeApi *api, RimeCommit *commit) {
    api->free_commit(commit);
}

static inline bool rg_get_context(RimeApi *api, RimeSessionId session,
                                  RimeContext *context) {
    memset(context, 0, sizeof(*context));
    RIME_STRUCT_INIT(RimeContext, *context);
    return api->get_context(session, context) != False;
}
static inline void rg_free_context(RimeApi *api, RimeContext *context) {
    api->free_context(context);
}

static inline void rg_initialize(RimeApi *api, const char *shared,
                                 const char *user) {
    RimeTraits traits;
    memset(&traits, 0, sizeof(traits));
    RIME_STRUCT_INIT(RimeTraits, traits);
    traits.shared_data_dir = shared;
    traits.user_data_dir = user;
    traits.distribution_name = "Byggrime";
    traits.distribution_code_name = "byggrime";
    traits.distribution_version = "0.1";
    /* app_name is intentionally the plain application name requested. */
    traits.app_name = "byggrime";
    api->setup(&traits);
    api->initialize(&traits);
}

#endif
