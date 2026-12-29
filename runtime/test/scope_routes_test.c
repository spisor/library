#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "check.h"
#include "hooks.h"
#include "http_fixture.h"
#include "pause.h"
#include "plugin_scope.h"
#include "runtime/http.h"
#include "runtime/routes.h"
#include "scope_fixture.h"
#include "scope_routes.h"
#include "scope_test_hooks.h"
#include "spisor/definition.h"
#include "spisor/json_allocation.h"
#include "thread.h"

/**
 * @file
 * runtime's `routes`: one route plugin registers the process's route, and every plugin's `http` request naming no
 * proxy of its own leaves the way it chooses, never directly when the route refuses or chooses a proxy its plugin may
 * not name. A proxy is a loopback fixture recording each CONNECT and refusing it, as intisy/download's own proxy tests
 * use one, and the destination a name no resolver knows, so only the proxy could have carried it; a direct request
 * reaches a loopback server over plain http, which intisy/download's test hook allows. Nothing reaches the internet.
 */

#define TUNNEL_TARGET "https://tunnel-target.invalid"
#define TUNNEL_URL TUNNEL_TARGET "/secret-path?key=hidden-query"
#define TUNNEL_ORIGIN "https://tunnel-target.invalid:443"
#define ROUTE_KEY "account-7"
#define OVERLAP_MILLISECONDS 400
#define WAIT_MILLISECONDS 10000.0
#define RECORDED_OUTCOMES 8
#define TEXT_SIZE 256

static scope_place place;

static int holds(const char *text, const char *part) {
    return text != NULL && part != NULL && strstr(text, part) != NULL;
}

static size_t occurrences(const char *text, const char *part) {
    size_t count = 0;
    for (const char *at = text; at != NULL && (at = strstr(at, part)) != NULL; at++) {
        count++;
    }
    return count;
}

/** One outcome the route heard, its texts copied. */
typedef struct heard_outcome {
    char plugin[TEXT_SIZE];
    char origin[TEXT_SIZE];
    char route_key[TEXT_SIZE];
    char proxy[TEXT_SIZE];
    int had_route_key;
    int had_proxy;
    uint32_t kind;
    uint64_t latency;
} heard_outcome;

/**
 * A route the test steers: what `choose` answers, and whether it waits inside until the test lets it go; and what it
 * recorded: the last question, every outcome, and how many choices and refusals it handed out are still unreleased.
 */
typedef struct test_route {
    runtime_route definition;
    spisor_mutex lock;
    runtime_condition changed;
    spisor_status answer;
    const char *proxy;
    const char *proxy_user;
    const char *proxy_password;
    int waits;
    int fills_both;
    const runtime_http *inner_http;
    const char *inner_url;
    spisor_status inner_answer;
    const runtime_routes *inner_routes;
    spisor_status unregister_answer;
    char unregister_detail[TEXT_SIZE];
    int inside;
    int let_go;
    int asked;
    char plugin[TEXT_SIZE];
    char origin[TEXT_SIZE];
    char route_key[TEXT_SIZE];
    int had_route_key;
    heard_outcome outcomes[RECORDED_OUTCOMES];
    int heard;
    int choices_held;
    int refusals_held;
} test_route;

static void copy_into(char *target, const char *text) {
    snprintf(target, TEXT_SIZE, "%s", text == NULL ? "" : text);
}

static runtime_http_request request_of(const char *url);
static spisor_status open_and_release(const runtime_http *http, const runtime_http_request *request, char *detail);

/**
 * Sends the one request, and the one unregister, the test asked `choose` to send through the route plugin's own
 * services, the first time only.
 */
static void send_from_inside(test_route *route) {
    char detail[TEXT_SIZE];
    spisor_mutex_lock(&route->lock);
    const runtime_http *http = route->inner_http;
    const runtime_routes *routes = route->inner_routes;
    route->inner_http = NULL;
    route->inner_routes = NULL;
    spisor_mutex_unlock(&route->lock);
    if (http != NULL) {
        runtime_http_request request = request_of(route->inner_url);
        route->inner_answer = open_and_release(http, &request, detail);
    }
    if (routes != NULL) {
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        route->unregister_answer = routes->unregister_route(routes->context, &refusal);
        copy_into(route->unregister_detail, refusal.detail);
        routes->release_refusal(routes->context, &refusal);
    }
}

/** Waits inside `choose` until the test lets it go, saying it is inside first. */
static void wait_if_asked_to(test_route *route) {
    spisor_mutex_lock(&route->lock);
    if (route->waits) {
        route->inside = 1;
        runtime_condition_wake_all(&route->changed);
        while (!route->let_go) {
            runtime_condition_wait(&route->changed, &route->lock);
        }
    }
    spisor_mutex_unlock(&route->lock);
}

/** The choice's texts, each copied into one block its storage holds, so the release can overwrite them. */
static spisor_status fill_choice(test_route *route, runtime_route_choice *choice) {
    size_t length = 0;
    const char *texts[3] = {route->proxy, route->proxy_user, route->proxy_password};
    const char **members[3] = {&choice->proxy, &choice->proxy_user, &choice->proxy_password};
    char *block;
    for (size_t index = 0; index < 3; index++) {
        length += texts[index] == NULL ? 0 : strlen(texts[index]) + 1;
    }
    block = spisor_memory_allocate(length + 1);
    if (block == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    choice->storage = block;
    for (size_t index = 0; index < 3; index++) {
        if (texts[index] != NULL) {
            strcpy(block, texts[index]);
            *members[index] = block;
            block += strlen(texts[index]) + 1;
        }
    }
    route->choices_held++;
    return SPISOR_OK;
}

static spisor_status choose_way(void *context, const runtime_route_question *question, runtime_route_choice *choice,
                                spisor_refusal *refusal) {
    test_route *route = context;
    spisor_status status;
    send_from_inside(route);
    wait_if_asked_to(route);
    spisor_mutex_lock(&route->lock);
    route->asked++;
    copy_into(route->plugin, question->plugin);
    copy_into(route->origin, question->origin);
    copy_into(route->route_key, question->route_key);
    route->had_route_key = question->route_key != NULL;
    if (route->answer != SPISOR_OK) {
        status = spisor_refuse_as(refusal, route->answer, "the route plugin's own reason, naming /secret-path", "none");
        route->refusals_held += refusal->storage != NULL ? 1 : 0;
        if (route->fills_both) {
            (void)fill_choice(route, choice);
        }
    } else {
        status = fill_choice(route, choice);
        if (route->fills_both) {
            (void)spisor_refuse_as(refusal, SPISOR_REFUSED, "a refusal beside a choice", "none");
            route->refusals_held += refusal->storage != NULL ? 1 : 0;
        }
    }
    spisor_mutex_unlock(&route->lock);
    return status;
}

static spisor_status hear_outcome(void *context, const runtime_route_outcome *outcome) {
    test_route *route = context;
    spisor_mutex_lock(&route->lock);
    if (route->heard < RECORDED_OUTCOMES) {
        heard_outcome *heard = &route->outcomes[route->heard];
        copy_into(heard->plugin, outcome->plugin);
        copy_into(heard->origin, outcome->origin);
        copy_into(heard->route_key, outcome->route_key);
        copy_into(heard->proxy, outcome->proxy);
        heard->had_route_key = outcome->route_key != NULL;
        heard->had_proxy = outcome->proxy != NULL;
        heard->kind = outcome->kind;
        heard->latency = outcome->latency_milliseconds;
    }
    route->heard++;
    spisor_mutex_unlock(&route->lock);
    return SPISOR_OK;
}

/** Overwrites the choice's texts before freeing them, so a reader of a released choice reads no proxy it chose. */
static void release_choice(void *context, runtime_route_choice *choice) {
    test_route *route = context;
    const char *texts[3] = {choice->proxy, choice->proxy_user, choice->proxy_password};
    for (size_t index = 0; index < 3; index++) {
        if (texts[index] != NULL) {
            memset((char *)texts[index], 'x', strlen(texts[index]));
        }
    }
    if (choice->storage != NULL) {
        spisor_mutex_lock(&route->lock);
        route->choices_held--;
        spisor_mutex_unlock(&route->lock);
    }
    spisor_memory_release(choice->storage);
    SPISOR_CLEAR_ANSWER(choice, SPISOR_SHAPE_THROUGH(runtime_route_choice, storage));
}

static void release_route_refusal(void *context, spisor_refusal *refusal) {
    test_route *route = context;
    if (refusal != NULL && refusal->storage != NULL) {
        spisor_mutex_lock(&route->lock);
        route->refusals_held--;
        spisor_mutex_unlock(&route->lock);
    }
    spisor_release_refusal(NULL, refusal);
}

static void start_route(test_route *route, spisor_status answer, const char *proxy) {
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    memset(route, 0, sizeof *route);
    route->lock = unlocked;
    runtime_condition_init(&route->changed);
    route->answer = answer;
    route->proxy = proxy;
    route->definition.size = (uint32_t)sizeof route->definition;
    route->definition.context = route;
    route->definition.choose = choose_way;
    route->definition.hear = hear_outcome;
    route->definition.release_choice = release_choice;
    route->definition.release_refusal = release_route_refusal;
}

/** Checks the route released every choice and refusal it handed out, and frees what it holds. */
static void end_route(test_route *route) {
    CHECK(route->choices_held == 0 && route->refusals_held == 0);
    runtime_condition_destroy(&route->changed);
}

static int asked(test_route *route) {
    spisor_mutex_lock(&route->lock);
    int count = route->asked;
    spisor_mutex_unlock(&route->lock);
    return count;
}

static weivel_status open_scope(const char *manifest, weivel_standard_scope *scope) {
    const weivel_standard_scopes *scopes = scopes_definition();
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_status status;
    *scope = (weivel_standard_scope)WEIVEL_INIT(weivel_standard_scope);
    status = scopes->open(scopes->context, manifest, scope, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        fprintf(stderr, "the scope of %s did not open: %d \"%s\"\n", manifest, (int)status,
                refusal.detail == NULL ? "" : refusal.detail);
    }
    scopes->release_refusal(scopes->context, &refusal);
    return status;
}

static void release_scope(weivel_standard_scope *scope) {
    scopes_definition()->release_scope(NULL, scope);
}

static const void *service_of(const weivel_standard_scope *scope, const char *id) {
    for (size_t index = 0; scope->services != NULL && index < scope->service_count; index++) {
        if (strcmp(scope->services[index].id, id) == 0) {
            return scope->services[index].definition;
        }
    }
    return NULL;
}

static const runtime_http *http_of(const weivel_standard_scope *scope) {
    return service_of(scope, RUNTIME_HTTP_SERVICE);
}

static const runtime_routes *routes_of(const weivel_standard_scope *scope) {
    return service_of(scope, RUNTIME_ROUTES_SERVICE);
}

/**
 * Writes a route plugin `id`, granted routes, whose proxies are the JSON list `proxies` its setting holds, and which
 * reaches the origin `api` its own `api` setting holds.
 */
static char *router_manifest(const char *id, const char *proxies, const char *api) {
    char text[2048];
    char name[96];
    snprintf(text, sizeof text,
             "{\"id\": \"%s\", \"config\": {\"name\": \"%s\", \"defaults\": {\"proxies\": %s, \"api\": \"%s\"}}, "
             "\"settings\": {\"proxies\": {\"type\": \"list\"}, \"api\": {\"type\": \"text\"}}, "
             "\"access\": [{\"kind\": \"network\", \"mode\": \"route\", \"target\": \"any\"}, "
             "{\"kind\": \"network\", \"mode\": \"proxy\", \"target\": \"setting:proxies\"}, "
             "{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}]}",
             id, id, proxies, api);
    snprintf(name, sizeof name, "%s.json", id);
    return write_manifest(&place, name, text);
}

/**
 * Writes a requesting plugin `id` reaching the tunnel target, its `api` setting's origin `api`, and the origin its
 * `relay` setting holds, `relay`.
 */
static char *asker_manifest(const char *id, const char *api, const char *relay) {
    char text[2048];
    char name[96];
    snprintf(text, sizeof text,
             "{\"id\": \"%s\", \"config\": {\"name\": \"%s\", \"defaults\": {\"api\": \"%s\", \"relay\": \"%s\"}}, "
             "\"settings\": {\"api\": {\"type\": \"text\"}, \"relay\": {\"type\": \"text\"}}, "
             "\"access\": [{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"" TUNNEL_TARGET "\"}, "
             "{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}, "
             "{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:relay\"}]}",
             id, id, api, relay);
    snprintf(name, sizeof name, "%s.json", id);
    return write_manifest(&place, name, text);
}

static void origin_of(char *origin, size_t capacity, const http_fixture *fixture) {
    snprintf(origin, capacity, "http://127.0.0.1:%u", (unsigned)http_fixture_port(fixture));
}

static spisor_status register_on(const runtime_routes *routes, test_route *route, spisor_refusal *refusal) {
    runtime_route_registration registration = SPISOR_INIT(runtime_route_registration);
    registration.route = &route->definition;
    return routes->register_route(routes->context, &registration, refusal);
}

static runtime_http_request request_of(const char *url) {
    runtime_http_request request = SPISOR_INIT(runtime_http_request);
    request.url = url;
    request.deadline_milliseconds = 10000;
    request.idle_milliseconds = 10000;
    request.connect_milliseconds = 5000;
    return request;
}

/** Releases what an open answered: its headers, then its body. */
static void release_answer(const runtime_http *http, runtime_http_response *response) {
    runtime_http_body *body = response->body;
    http->release_response(http->context, response);
    http->release_body(http->context, body);
}

/** Opens `request` and releases what it answered, answering its status and copying its refusal's detail. */
static spisor_status open_and_release(const runtime_http *http, const runtime_http_request *request, char *detail) {
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status = http->open(http->context, request, &response, &refusal);
    copy_into(detail, refusal.detail);
    release_answer(http, &response);
    http->release_refusal(http->context, &refusal);
    return status;
}

/** A route plugin, a requesting plugin and a proxy fixture, each opened fresh for one test. */
typedef struct route_world {
    http_fixture *proxy;
    http_fixture *server;
    char proxy_origin[96];
    char server_origin[96];
    char server_url[128];
    char *router_manifest;
    char *asker_manifest;
    weivel_standard_scope router;
    weivel_standard_scope asker;
    const runtime_routes *routes;
    const runtime_http *http;
} route_world;

static int open_world(route_world *world, const char *router_id, const char *asker_id) {
    char proxies[160];
    static const http_route route = {"/small", 200, NULL, "small body", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    memset(world, 0, sizeof *world);
    world->proxy = http_fixture_start_proxy();
    world->server = http_fixture_start(&route, 1);
    origin_of(world->proxy_origin, sizeof world->proxy_origin, world->proxy);
    origin_of(world->server_origin, sizeof world->server_origin, world->server);
    snprintf(world->server_url, sizeof world->server_url, "%s/small", world->server_origin);
    snprintf(proxies, sizeof proxies, "[\"%s\"]", world->proxy_origin);
    world->router_manifest = router_manifest(router_id, proxies, world->server_origin);
    world->asker_manifest = asker_manifest(asker_id, world->server_origin, world->proxy_origin);
    CHECK(open_scope(world->router_manifest, &world->router) == WEIVEL_STATUS_OK);
    CHECK(open_scope(world->asker_manifest, &world->asker) == WEIVEL_STATUS_OK);
    world->routes = routes_of(&world->router);
    world->http = http_of(&world->asker);
    CHECK(world->routes != NULL && world->http != NULL);
    return world->routes != NULL && world->http != NULL;
}

/** Releases both scopes and stops both fixtures, answering what the proxy and the server each received, freed. */
static void close_world(route_world *world, char **proxy_log, char **server_log) {
    release_scope(&world->asker);
    release_scope(&world->router);
    char *proxy = http_fixture_stop(world->proxy);
    char *server = http_fixture_stop(world->server);
    if (proxy_log != NULL) {
        *proxy_log = proxy;
    } else {
        spisor_memory_release(proxy);
    }
    if (server_log != NULL) {
        *server_log = server;
    } else {
        spisor_memory_release(server);
    }
    spisor_memory_release(world->router_manifest);
    spisor_memory_release(world->asker_manifest);
}

static void routes_are_offered_only_to_a_plugin_granted_them(void) {
    route_world world;
    if (open_world(&world, "offered", "unoffered")) {
        const weivel_standard_scope_service *service = &world.router.services[2];
        test_route route;
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        const runtime_routes *ungranted = &((runtime_plugin_scope *)world.asker.storage)->routes;
        CHECK(world.router.service_count == 3 && world.asker.service_count == 2 && routes_of(&world.asker) == NULL);
        CHECK(service->description != NULL &&
              weivel_standard_description_check(service->description, NULL) == WEIVEL_STATUS_OK &&
              strcmp(service->description->definition, "runtime_routes") == 0);
        start_route(&route, SPISOR_OK, NULL);
        CHECK(register_on(ungranted, &route, &refusal) == SPISOR_REFUSED);
        CHECK(holds(refusal.detail, "unoffered may not register a route") && holds(refusal.detail, "mode route"));
        ungranted->release_refusal(ungranted->context, &refusal);
        end_route(&route);
    }
    close_world(&world, NULL, NULL);
}

static void a_second_route_is_refused_naming_the_first(void) {
    route_world world;
    weivel_standard_scope second = WEIVEL_INIT(weivel_standard_scope);
    char *second_manifest = router_manifest("secondrouter", "[]", "");
    if (open_world(&world, "firstrouter", "secondasker") && open_scope(second_manifest, &second) == WEIVEL_STATUS_OK) {
        test_route first_route;
        test_route second_route;
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        const runtime_routes *second_routes = routes_of(&second);
        start_route(&first_route, SPISOR_OK, NULL);
        start_route(&second_route, SPISOR_OK, NULL);
        CHECK(register_on(world.routes, &first_route, NULL) == SPISOR_OK);
        CHECK(second_routes != NULL && register_on(second_routes, &second_route, &refusal) == SPISOR_REFUSED);
        CHECK(holds(refusal.detail, "registered already, by firstrouter"));
        second_routes->release_refusal(second_routes->context, &refusal);
        CHECK(register_on(world.routes, &second_route, &refusal) == SPISOR_REFUSED);
        CHECK(holds(refusal.detail, "registered already, by firstrouter"));
        world.routes->release_refusal(world.routes->context, &refusal);
        CHECK(second_routes->unregister_route(second_routes->context, NULL) == SPISOR_NONE);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        CHECK(register_on(second_routes, &second_route, NULL) == SPISOR_OK);
        CHECK(second_routes->unregister_route(second_routes->context, NULL) == SPISOR_OK);
        end_route(&first_route);
        end_route(&second_route);
    }
    release_scope(&second);
    close_world(&world, NULL, NULL);
    spisor_memory_release(second_manifest);
}

/** After `end` ends the route, a request leaves directly again and the route is never asked. */
static void expect_the_route_ended(route_world *world, test_route *route) {
    char detail[TEXT_SIZE];
    int before = asked(route);
    runtime_http_request request = request_of(world->server_url);
    CHECK(open_and_release(world->http, &request, detail) == SPISOR_OK);
    CHECK(asked(route) == before);
}

static void unregistering_ends_the_route(void) {
    route_world world;
    if (open_world(&world, "unregistering", "unregisteredasker")) {
        test_route route;
        char detail[TEXT_SIZE];
        start_route(&route, SPISOR_REFUSED, NULL);
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        runtime_http_request request = request_of(world.server_url);
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_REFUSED && asked(&route) == 1);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        expect_the_route_ended(&world, &route);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_NONE);
        end_route(&route);
    }
    close_world(&world, NULL, NULL);
}

static void the_route_plugins_release_ends_the_route(void) {
    route_world world;
    if (open_world(&world, "releasedrouter", "releasedasker")) {
        test_route route;
        test_route next;
        weivel_standard_scope again;
        start_route(&route, SPISOR_REFUSED, NULL);
        start_route(&next, SPISOR_OK, NULL);
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        release_scope(&world.router);
        expect_the_route_ended(&world, &route);
        CHECK(open_scope(world.router_manifest, &again) == WEIVEL_STATUS_OK);
        const runtime_routes *routes = routes_of(&again);
        CHECK(routes != NULL && register_on(routes, &next, NULL) == SPISOR_OK);
        release_scope(&again);
        end_route(&route);
        end_route(&next);
    }
    close_world(&world, NULL, NULL);
}

/** An `open` on a thread of its own, and what it answered. */
typedef struct opening {
    const runtime_http *http;
    const char *url;
    spisor_status answer;
    char detail[TEXT_SIZE];
} opening;

static void open_on_its_thread(void *argument) {
    opening *call = argument;
    runtime_http_request request = request_of(call->url);
    call->answer = open_and_release(call->http, &request, call->detail);
}

/** Something that must wait for the route's `choose`, run on a thread of its own, and whether it has returned. */
typedef struct ending {
    route_world *world;
    int unregisters;
    spisor_mutex lock;
    int returned;
    spisor_status answer;
} ending;

static void end_on_its_thread(void *argument) {
    ending *end = argument;
    spisor_status answer = SPISOR_OK;
    if (end->unregisters) {
        answer = end->world->routes->unregister_route(end->world->routes->context, NULL);
    } else {
        release_scope(&end->world->router);
    }
    spisor_mutex_lock(&end->lock);
    end->returned = 1;
    end->answer = answer;
    spisor_mutex_unlock(&end->lock);
}

static int has_returned(ending *end) {
    spisor_mutex_lock(&end->lock);
    int returned = end->returned;
    spisor_mutex_unlock(&end->lock);
    return returned;
}

static int await_inside(test_route *route) {
    double deadline = runtime_clock_milliseconds() + WAIT_MILLISECONDS;
    spisor_mutex_lock(&route->lock);
    while (!route->inside && runtime_clock_milliseconds() < deadline) {
        runtime_condition_wait_for(&route->changed, &route->lock, deadline - runtime_clock_milliseconds());
    }
    int inside = route->inside;
    spisor_mutex_unlock(&route->lock);
    return inside;
}

static void let_go(test_route *route) {
    spisor_mutex_lock(&route->lock);
    route->let_go = 1;
    runtime_condition_wake_all(&route->changed);
    spisor_mutex_unlock(&route->lock);
}

/**
 * Ends the route, by unregistering it or by releasing its plugin's scope, while `choose` runs on another thread, and
 * requires the end to wait for it: a route plugin frees its route once the end returned, so a `choose` still running
 * would run on freed memory. A defect returns at once, so the overlap catches it on any machine.
 */
static void ending_the_route_waits_for_a_choose_running(int unregisters) {
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    route_world world;
    if (open_world(&world, unregisters ? "unregisterwaits" : "releasewaits", unregisters ? "waitasker" : "waitasker2")) {
        test_route route;
        runtime_thread open_thread;
        runtime_thread end_thread;
        opening call = {world.http, world.server_url, SPISOR_MALFORMED, ""};
        ending end = {&world, unregisters, unlocked, 0, SPISOR_MALFORMED};
        start_route(&route, SPISOR_OK, NULL);
        route.waits = 1;
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        CHECK(runtime_thread_start(&open_thread, open_on_its_thread, &call));
        if (await_inside(&route)) {
            CHECK(runtime_thread_start(&end_thread, end_on_its_thread, &end));
            runtime_pause_milliseconds(OVERLAP_MILLISECONDS);
            if (has_returned(&end)) {
                fprintf(stderr, "the route ended while its choose was still running\n");
                check_failures++;
            }
            let_go(&route);
            runtime_thread_join(&end_thread);
        } else {
            fprintf(stderr, "the route's choose was never asked\n");
            check_failures++;
            let_go(&route);
        }
        runtime_thread_join(&open_thread);
        CHECK(call.answer == SPISOR_OK && has_returned(&end));
        CHECK(!unregisters || end.answer == SPISOR_OK);
        expect_the_route_ended(&world, &route);
        end_route(&route);
    }
    close_world(&world, NULL, NULL);
}

/** An `open` on a thread of its own that says when it returned, so a test waits for it within a bound. */
typedef struct bounded_opening {
    opening call;
    spisor_mutex lock;
    int returned;
} bounded_opening;

static void open_and_say_so(void *argument) {
    bounded_opening *opening_call = argument;
    open_on_its_thread(&opening_call->call);
    spisor_mutex_lock(&opening_call->lock);
    opening_call->returned = 1;
    spisor_mutex_unlock(&opening_call->lock);
}

static int returned_within(bounded_opening *opening_call, double milliseconds) {
    double deadline = runtime_clock_milliseconds() + milliseconds;
    for (;;) {
        spisor_mutex_lock(&opening_call->lock);
        int returned = opening_call->returned;
        spisor_mutex_unlock(&opening_call->lock);
        if (returned || runtime_clock_milliseconds() >= deadline) {
            return returned;
        }
        runtime_pause_milliseconds(20);
    }
}

/**
 * A route unregistering itself from inside its own `choose` is refused, rather than waiting for the call it is in.
 * The request runs on a thread of its own and is waited for within a bound, so a regression fails instead of hanging.
 */
static void a_route_cannot_unregister_itself_from_inside_its_call(void) {
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    route_world world;
    if (open_world(&world, "selfender", "selfenderasker")) {
        static test_route route;
        static bounded_opening opening_call;
        runtime_thread thread;
        start_route(&route, SPISOR_OK, NULL);
        route.inner_routes = world.routes;
        route.unregister_answer = SPISOR_MALFORMED;
        opening_call = (bounded_opening){{world.http, world.server_url, SPISOR_MALFORMED, ""}, unlocked, 0};
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        CHECK(runtime_thread_start(&thread, open_and_say_so, &opening_call));
        if (!returned_within(&opening_call, WAIT_MILLISECONDS)) {
            fprintf(stderr, "a route unregistering itself from inside its choose never returned\n");
            exit(1);
        }
        runtime_thread_join(&thread);
        CHECK(opening_call.call.answer == SPISOR_OK && route.unregister_answer == SPISOR_REFUSED);
        CHECK(holds(route.unregister_detail, "cannot end itself from inside its own"));
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        end_route(&route);
    }
    close_world(&world, NULL, NULL);
}

static void unregistering_waits_for_a_choose_running(void) {
    ending_the_route_waits_for_a_choose_running(1);
}

static void the_route_plugins_release_waits_for_a_choose_running(void) {
    ending_the_route_waits_for_a_choose_running(0);
}

/**
 * A request leaves through the proxy the route chose, with the credentials it chose, and the route was asked with the
 * plugin's id, the destination's origin alone and the request's route key; the proxy refusing the tunnel is the
 * transfer's failure, heard once, never a refusal of the route.
 */
static void a_request_leaves_through_the_proxy_the_route_chose(void) {
    route_world world;
    char *proxy_log = NULL;
    char *server_log = NULL;
    if (open_world(&world, "proxyrouter", "proxyasker")) {
        test_route route;
        char detail[TEXT_SIZE];
        start_route(&route, SPISOR_OK, world.proxy_origin);
        route.proxy_user = "pooluser";
        route.proxy_password = "poolpass";
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        runtime_http_request request = request_of(TUNNEL_URL);
        request.route_key = ROUTE_KEY;
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_REFUSED);
        CHECK(!holds(detail, "route of") && !holds(detail, "access"));
        CHECK(holds(detail, "the proxy named by the plugin that routes requests refused to carry the request there"));
        CHECK(!holds(detail, "127.0.0.1"));
        CHECK(asked(&route) == 1 && strcmp(route.plugin, "proxyasker") == 0);
        check_text(route.origin, TUNNEL_ORIGIN, "the destination's origin the route was asked with");
        check_text(route.route_key, ROUTE_KEY, "the route key the route was asked with");
        CHECK(route.heard == 1 && route.outcomes[0].kind == RUNTIME_ROUTE_FAILED);
        check_text(route.outcomes[0].proxy, world.proxy_origin, "the proxy the route heard of");
        check_text(route.outcomes[0].route_key, ROUTE_KEY, "the route key the route heard of");
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        end_route(&route);
    }
    close_world(&world, &proxy_log, &server_log);
    CHECK(occurrences(proxy_log, "CONNECT tunnel-target.invalid:443 ") >= 1);
    CHECK(holds(proxy_log, "Proxy-Authorization: Basic cG9vbHVzZXI6cG9vbHBhc3M="));
    CHECK(server_log != NULL && server_log[0] == '\0');
    spisor_memory_release(proxy_log);
    spisor_memory_release(server_log);
}

/**
 * A route choosing no proxy sends the request directly, hears it succeeded once with its latency, and hears it limited
 * once when the plugin reports it; a request naming no route key asks with none.
 */
static void a_route_choosing_no_proxy_sends_directly_and_hears_each_outcome_once(void) {
    route_world world;
    char *proxy_log = NULL;
    char *server_log = NULL;
    if (open_world(&world, "directrouter", "directasker")) {
        test_route route;
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        runtime_http_request request = request_of(world.server_url);
        start_route(&route, SPISOR_OK, NULL);
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        CHECK(world.http->open(world.http->context, &request, &response, NULL) == SPISOR_OK);
        CHECK(response.status == 200 && asked(&route) == 1 && !route.had_route_key);
        CHECK(route.heard == 1 && route.outcomes[0].kind == RUNTIME_ROUTE_SUCCEEDED && !route.outcomes[0].had_proxy);
        CHECK(route.outcomes[0].latency < (uint64_t)WAIT_MILLISECONDS);
        check_text(route.outcomes[0].origin, world.server_origin, "the origin the route heard of");
        CHECK(world.http->limited(world.http->context, response.body, NULL) == SPISOR_OK);
        CHECK(route.heard == 2 && route.outcomes[1].kind == RUNTIME_ROUTE_LIMITED &&
              strcmp(route.outcomes[1].plugin, "directasker") == 0);
        release_answer(world.http, &response);
        CHECK(route.heard == 2);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        end_route(&route);
    }
    close_world(&world, &proxy_log, &server_log);
    CHECK(proxy_log != NULL && proxy_log[0] == '\0' && occurrences(server_log, "GET /small ") == 1);
    spisor_memory_release(proxy_log);
    spisor_memory_release(server_log);
}

/**
 * Opens a url of the server through a route answering as `route` does, expecting it refused naming the route plugin
 * and the server's origin alone. The server is one the plugin reaches directly, so a request sent directly would show
 * in its log.
 */
static void expect_refused_naming_the_route(route_world *world, test_route *route, const char *reason,
                                            const char *absent) {
    char detail[TEXT_SIZE];
    char url[160];
    snprintf(url, sizeof url, "%s/secret-path?key=hidden-query", world->server_origin);
    runtime_http_request request = request_of(url);
    CHECK(register_on(world->routes, route, NULL) == SPISOR_OK);
    CHECK(open_and_release(world->http, &request, detail) == SPISOR_REFUSED);
    if (!holds(detail, "the route of refuser") || !holds(detail, reason) || holds(detail, "secret-path") ||
        holds(detail, "hidden-query") || (absent != NULL && holds(detail, absent))) {
        fprintf(stderr, "expected a refusal naming the route plugin and %s, got \"%s\"\n", reason, detail);
        check_failures++;
    }
    CHECK(asked(route) == 1 && route->heard == 0);
    CHECK(world->routes->unregister_route(world->routes->context, NULL) == SPISOR_OK);
}

/**
 * A tunnel to a name no resolver knows, through a proxy the route plugin's access does not name, is refused before the
 * proxy is contacted. The destination is no loopback host, which intisy/download would refuse to send through any
 * proxy, so only the access check keeps the CONNECT out of the undeclared proxy's log.
 */
static void expect_a_tunnel_through_an_undeclared_proxy_refused(route_world *world, const char *undeclared_origin) {
    test_route route;
    char detail[TEXT_SIZE];
    runtime_http_request request = request_of(TUNNEL_URL);
    start_route(&route, SPISOR_OK, undeclared_origin);
    CHECK(register_on(world->routes, &route, NULL) == SPISOR_OK);
    CHECK(open_and_release(world->http, &request, detail) == SPISOR_REFUSED &&
          holds(detail, "with a proxy no network access of mode proxy"));
    CHECK(world->routes->unregister_route(world->routes->context, NULL) == SPISOR_OK);
    end_route(&route);
}

/**
 * A route that refuses, fails, cannot say what came of its choosing, answers a choice that cannot be sent, or chooses a
 * proxy its plugin's access does not name refuses the request, naming the route plugin and the origin alone; nothing is
 * sent, so the request never goes directly, and the route hears nothing.
 */
static void a_route_that_refuses_or_chooses_wrongly_refuses_the_request(void) {
    route_world world;
    char *proxy_log = NULL;
    char *server_log = NULL;
    http_fixture *undeclared = http_fixture_start_proxy();
    char undeclared_origin[96];
    origin_of(undeclared_origin, sizeof undeclared_origin, undeclared);
    if (open_world(&world, "refuser", "refusedasker")) {
        test_route route;
        char reason[TEXT_SIZE];
        snprintf(reason, sizeof reason, "chose no way for refusedasker's request to %s",
                 world.server_origin);
        start_route(&route, SPISOR_REFUSED, NULL);
        expect_refused_naming_the_route(&world, &route, reason, NULL);
        end_route(&route);
        start_route(&route, SPISOR_OUT_OF_MEMORY, NULL);
        expect_refused_naming_the_route(&world, &route, "chose no way", NULL);
        end_route(&route);
        start_route(&route, SPISOR_OUTCOME_UNKNOWN, NULL);
        expect_refused_naming_the_route(&world, &route, "chose no way", "refused to choose");
        end_route(&route);
        start_route(&route, SPISOR_OK, NULL);
        route.proxy_user = "lonely";
        expect_refused_naming_the_route(&world, &route, "a choice that cannot be sent", NULL);
        end_route(&route);
        start_route(&route, SPISOR_OK, undeclared_origin);
        expect_refused_naming_the_route(&world, &route, "with a proxy no network access of mode proxy",
                                        undeclared_origin);
        end_route(&route);
        start_route(&route, SPISOR_OK, world.server_origin);
        expect_refused_naming_the_route(&world, &route, "with a proxy no network access of mode proxy",
                                        NULL);
        end_route(&route);
        expect_a_tunnel_through_an_undeclared_proxy_refused(&world, undeclared_origin);
    }
    close_world(&world, &proxy_log, &server_log);
    char *undeclared_log = http_fixture_stop(undeclared);
    CHECK(proxy_log != NULL && proxy_log[0] == '\0' && server_log != NULL && server_log[0] == '\0');
    if (undeclared_log == NULL || undeclared_log[0] != '\0') {
        fprintf(stderr, "the undeclared proxy was sent \"%s\"\n", undeclared_log == NULL ? "" : undeclared_log);
        check_failures++;
    }
    spisor_memory_release(proxy_log);
    spisor_memory_release(server_log);
    spisor_memory_release(undeclared_log);
}

/**
 * The choice is copied before it is checked and released before the request is sent: the test route overwrites its
 * texts at their release, so a proxy read from the released choice would be neither the declared one nor sent.
 */
static void the_choice_is_copied_before_it_is_released(void) {
    route_world world;
    char *proxy_log = NULL;
    if (open_world(&world, "copiedrouter", "copiedasker")) {
        test_route route;
        char detail[TEXT_SIZE];
        start_route(&route, SPISOR_OK, world.proxy_origin);
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        runtime_http_request request = request_of(TUNNEL_URL);
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_REFUSED && !holds(detail, "route of"));
        CHECK(route.choices_held == 0);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        end_route(&route);
    }
    close_world(&world, &proxy_log, NULL);
    CHECK(holds(proxy_log, "CONNECT tunnel-target.invalid:443 "));
    spisor_memory_release(proxy_log);
}

/**
 * A destination the requesting plugin may not reach is refused by its own access before the route is asked, and a
 * request naming its own proxy is never routed: it is checked against the plugin's access as before.
 */
static void a_request_naming_its_own_proxy_or_an_undeclared_origin_is_never_routed(void) {
    route_world world;
    char *proxy_log = NULL;
    if (open_world(&world, "bypassedrouter", "bypassasker")) {
        test_route route;
        char detail[TEXT_SIZE];
        start_route(&route, SPISOR_REFUSED, NULL);
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        runtime_http_request request = request_of("https://undeclared.invalid/x");
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_REFUSED && holds(detail, "may not reach"));
        request = request_of(TUNNEL_URL);
        request.proxy = world.proxy_origin;
        request.route_key = ROUTE_KEY;
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_REFUSED && !holds(detail, "route of"));
        request.proxy = "http://127.0.0.1:9";
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_REFUSED &&
              holds(detail, "may not send through the proxy"));
        CHECK(asked(&route) == 0 && route.heard == 0);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        end_route(&route);
    }
    close_world(&world, &proxy_log, NULL);
    CHECK(occurrences(proxy_log, "CONNECT tunnel-target.invalid:443 ") == 1);
    spisor_memory_release(proxy_log);
}

/**
 * A route whose `choose` sends a request of its own plugin is not asked again for it: the route plugin's own requests
 * leave directly, so a route that reaches out to choose ends.
 */
static void the_route_plugins_own_requests_are_never_routed(void) {
    route_world world;
    char *server_log = NULL;
    if (open_world(&world, "selfrouter", "selfasker")) {
        test_route route;
        char detail[TEXT_SIZE];
        runtime_http_request request = request_of(world.server_url);
        start_route(&route, SPISOR_OK, NULL);
        route.inner_http = http_of(&world.router);
        route.inner_url = world.server_url;
        route.inner_answer = SPISOR_MALFORMED;
        CHECK(route.inner_http != NULL && register_on(world.routes, &route, NULL) == SPISOR_OK);
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_OK);
        CHECK(route.inner_answer == SPISOR_OK && asked(&route) == 1 && route.heard == 1);
        CHECK(strcmp(route.plugin, "selfasker") == 0);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        end_route(&route);
    }
    close_world(&world, NULL, &server_log);
    CHECK(occurrences(server_log, "GET /small ") == 2);
    spisor_memory_release(server_log);
}

/**
 * A request to this machine, or in clear to one in its network, is never handed to the route: a proxy could only carry
 * it elsewhere. So a route that sends everything through a proxy leaves a local endpoint reachable.
 */
static void a_request_that_stays_here_is_never_routed(void) {
    static const char *const never[] = {"http://127.0.0.1:1/", "https://127.0.0.1/", "https://localhost:8443/",
                                        "https://x.localhost/", "https://[::1]/", "https://127.0.0.2/",
                                        "https://[::ffff:127.0.0.1]/", "http://192.168.1.5/", "http://[fd00::1]/"};
    static const char *const always[] = {"https://api.example/", "https://192.168.1.5/", "http://api.example/",
                                         "https://localhost.example/"};
    route_world world;
    char *proxy_log = NULL;
    char *server_log = NULL;
    runtime_scope_test_route_every_url(0);
    for (size_t index = 0; index < sizeof never / sizeof never[0]; index++) {
        CHECK(!runtime_routes_carry(never[index]));
    }
    for (size_t index = 0; index < sizeof always / sizeof always[0]; index++) {
        CHECK(runtime_routes_carry(always[index]));
    }
    if (open_world(&world, "localrouter", "localasker")) {
        test_route route;
        char detail[TEXT_SIZE];
        start_route(&route, SPISOR_OK, world.proxy_origin);
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        runtime_http_request request = request_of(world.server_url);
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_OK);
        CHECK(asked(&route) == 0 && route.heard == 0);
        request = request_of(TUNNEL_URL);
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_REFUSED && asked(&route) == 1);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        end_route(&route);
    }
    close_world(&world, &proxy_log, &server_log);
    CHECK(occurrences(proxy_log, "CONNECT ") == 1 && occurrences(server_log, "GET /small ") == 1);
    spisor_memory_release(proxy_log);
    spisor_memory_release(server_log);
    runtime_scope_test_route_every_url(1);
}

/** A local server redirecting elsewhere would send a request past the route it was never handed to. */
static void a_redirect_off_this_machine_never_passes_a_route_by(void) {
    static const http_route away = {"/away", 302, "Location: " TUNNEL_URL "\r\n", "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL,
                                    0, 0};
    http_fixture *redirecting = http_fixture_start(&away, 1);
    weivel_standard_scope asker = WEIVEL_INIT(weivel_standard_scope);
    route_world world;
    char origin[96];
    char url[128];
    origin_of(origin, sizeof origin, redirecting);
    snprintf(url, sizeof url, "%s/away", origin);
    char *manifest = asker_manifest("strayasker", origin, "");
    runtime_scope_test_route_every_url(0);
    if (open_world(&world, "strayrouter", "unusedasker") && open_scope(manifest, &asker) == WEIVEL_STATUS_OK) {
        test_route route;
        char detail[TEXT_SIZE];
        start_route(&route, SPISOR_OK, world.proxy_origin);
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        runtime_http_request request = request_of(url);
        CHECK(open_and_release(http_of(&asker), &request, detail) == SPISOR_REFUSED);
        CHECK(holds(detail, "redirected to " TUNNEL_ORIGIN) && holds(detail, "route"));
        CHECK(asked(&route) == 0 && route.heard == 0);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        end_route(&route);
    }
    release_scope(&asker);
    close_world(&world, NULL, NULL);
    spisor_memory_release(http_fixture_stop(redirecting));
    spisor_memory_release(manifest);
    runtime_scope_test_route_every_url(1);
}

/** A route filling its choice beside a refusal, or its refusal beside a choice, has both released either way. */
static void a_route_filling_both_answers_has_both_released(void) {
    route_world world;
    if (open_world(&world, "bothrouter", "bothasker")) {
        test_route route;
        char detail[TEXT_SIZE];
        runtime_http_request request = request_of(world.server_url);
        start_route(&route, SPISOR_REFUSED, world.proxy_origin);
        route.fills_both = 1;
        CHECK(register_on(world.routes, &route, NULL) == SPISOR_OK);
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_REFUSED && holds(detail, "the route of"));
        CHECK(route.choices_held == 0 && route.refusals_held == 0);
        route.answer = SPISOR_OK;
        route.proxy = NULL;
        CHECK(open_and_release(world.http, &request, detail) == SPISOR_OK);
        CHECK(route.choices_held == 0 && route.refusals_held == 0);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_OK);
        end_route(&route);
    }
    close_world(&world, NULL, NULL);
}

/** A response no route chose a way for tells no one, so a plugin reports alike with or without a route. */
static void limited_on_a_response_no_route_chose_a_way_for_tells_no_one(void) {
    route_world world;
    if (open_world(&world, "absentrouter", "unroutedasker")) {
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        runtime_http_response closed = SPISOR_INIT(runtime_http_response);
        runtime_http_request request = request_of(world.server_url);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        CHECK(world.http->open(world.http->context, &request, &response, NULL) == SPISOR_OK);
        CHECK(world.http->limited(world.http->context, response.body, &refusal) == SPISOR_NONE);
        CHECK(refusal.detail == NULL);
        world.http->release_refusal(world.http->context, &refusal);
        CHECK(world.http->limited(world.http->context, closed.body, NULL) == SPISOR_MALFORMED);
        release_answer(world.http, &response);
    }
    close_world(&world, NULL, NULL);
}

static void a_registration_short_of_its_route_is_malformed(void) {
    route_world world;
    if (open_world(&world, "malformedrouter", "malformedasker")) {
        test_route route;
        runtime_route_registration registration = SPISOR_INIT(runtime_route_registration);
        start_route(&route, SPISOR_OK, NULL);
        CHECK(world.routes->register_route(world.routes->context, NULL, NULL) == SPISOR_MALFORMED);
        CHECK(world.routes->register_route(world.routes->context, &registration, NULL) == SPISOR_MALFORMED);
        route.definition.hear = NULL;
        registration.route = &route.definition;
        CHECK(world.routes->register_route(world.routes->context, &registration, NULL) == SPISOR_MALFORMED);
        CHECK(world.routes->unregister_route(world.routes->context, NULL) == SPISOR_NONE);
        end_route(&route);
    }
    close_world(&world, NULL, NULL);
}

typedef struct named_test {
    const char *name;
    void (*run)(void);
} named_test;

#define NAMED(test) {#test, test}

static const named_test TESTS[] = {
    NAMED(a_request_that_stays_here_is_never_routed),
    NAMED(a_redirect_off_this_machine_never_passes_a_route_by),
    NAMED(routes_are_offered_only_to_a_plugin_granted_them),
    NAMED(a_second_route_is_refused_naming_the_first),
    NAMED(unregistering_ends_the_route),
    NAMED(the_route_plugins_release_ends_the_route),
    NAMED(unregistering_waits_for_a_choose_running),
    NAMED(a_route_cannot_unregister_itself_from_inside_its_call),
    NAMED(the_route_plugins_release_waits_for_a_choose_running),
    NAMED(a_request_leaves_through_the_proxy_the_route_chose),
    NAMED(a_route_choosing_no_proxy_sends_directly_and_hears_each_outcome_once),
    NAMED(a_route_that_refuses_or_chooses_wrongly_refuses_the_request),
    NAMED(the_choice_is_copied_before_it_is_released),
    NAMED(a_request_naming_its_own_proxy_or_an_undeclared_origin_is_never_routed),
    NAMED(a_route_filling_both_answers_has_both_released),
    NAMED(the_route_plugins_own_requests_are_never_routed),
    NAMED(limited_on_a_response_no_route_chose_a_way_for_tells_no_one),
    NAMED(a_registration_short_of_its_route_is_malformed),
};

/** Runs every test, or with an argument only the tests whose names hold it. */
int main(int argument_count, char **arguments) {
    const char *only = argument_count > 1 ? arguments[1] : NULL;
    spisor_json_use_library_allocator();
    download_allow_plain_http(1);
    runtime_scope_test_route_every_url(1);
    start_scope_place(&place, "scope-routes", "routes");
    for (size_t index = 0; index < sizeof TESTS / sizeof TESTS[0]; index++) {
        if (only == NULL || strstr(TESTS[index].name, only) != NULL) {
            TESTS[index].run();
        }
    }
    runtime_scopes_end();
    scope_place_free(&place);
    return check_summary("scope_routes_test");
}
