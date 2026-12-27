#include "json_edit.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "json_style.h"
#include "spisor/json_write.h"

/** Where the member named name stands in its object: the last one so named, and its neighbours. */
typedef struct member_place {
    json_member found;
    json_member previous;
    json_member next;
    int has_previous;
    int has_next;
} member_place;

typedef enum place_answer { PLACE_FOUND, PLACE_ABSENT, PLACE_MALFORMED, PLACE_OUT_OF_MEMORY } place_answer;

static const char *segment_at(const cJSON *key, int depth) {
    return cJSON_GetArrayItem(key, depth)->valuestring;
}

static int last_depth(const cJSON *key) {
    return cJSON_GetArraySize(key) - 1;
}

static int document_root(const char *text, size_t length, json_span *root) {
    return json_span_value(text, length, 0, root) && text[root->start] == '{' &&
           json_span_skip_space(text, length, root->end) == length;
}

static int is_object(const char *text, json_span value) {
    return text[value.start] == '{';
}

static place_answer locate_member(const char *text, json_span object, const char *name, member_place *place) {
    json_members walk;
    json_members_start(&walk, text, object.end, object);
    json_member member;
    json_member before = {{0, 0}, {0, 0}};
    int seen = 0;
    int found = 0;
    int stepped;
    while ((stepped = json_members_next(&walk, &member)) == 1) {
        if (found && !place->has_next) {
            place->next = member;
            place->has_next = 1;
        }
        int named = json_span_key_is(text, member.key, name);
        if (named < 0) {
            return named == JSON_SPAN_KEY_OUT_OF_MEMORY ? PLACE_OUT_OF_MEMORY : PLACE_MALFORMED;
        }
        if (named) {
            place->found = member;
            place->previous = before;
            place->has_previous = seen;
            place->has_next = 0;
            found = 1;
        }
        before = member;
        seen = 1;
    }
    if (stepped < 0) {
        return PLACE_MALFORMED;
    }
    return found ? PLACE_FOUND : PLACE_ABSENT;
}

/** The object holding the member at key's depth: walked from root through key's first depth segments. */
static place_answer locate_object(const char *text, json_span root, const cJSON *key, int depth, json_span *object) {
    *object = root;
    for (int index = 0; index < depth; index++) {
        member_place place = {0};
        place_answer answer = locate_member(text, *object, segment_at(key, index), &place);
        if (answer != PLACE_FOUND) {
            return answer;
        }
        if (!is_object(text, place.found.value)) {
            return PLACE_MALFORMED;
        }
        *object = place.found.value;
    }
    return PLACE_FOUND;
}

static int splice(const char *text, size_t length, json_span replaced, const char *inserted, size_t inserted_length,
                  json_edit_text *edited) {
    size_t total = length - (replaced.end - replaced.start) + inserted_length;
    char *bytes = spisor_memory_allocate(total + 1);
    if (bytes == NULL) {
        return 0;
    }
    memcpy(bytes, text, replaced.start);
    memcpy(bytes + replaced.start, inserted, inserted_length);
    memcpy(bytes + replaced.start + inserted_length, text + replaced.end, length - replaced.end);
    bytes[total] = '\0';
    edited->bytes = bytes;
    edited->length = total;
    edited->splice.at = replaced.start;
    edited->splice.replaced_length = replaced.end - replaced.start;
    edited->splice.written_length = inserted_length;
    return 1;
}

static int copy_of(const char *text, size_t length, json_edit_text *edited) {
    json_span nothing = {0, 0};
    return splice(text, length, nothing, "", 0, edited);
}

/** value inside one object per key segment after depth, the innermost holding value. */
static cJSON *nested_value(const cJSON *key, int depth, const cJSON *value) {
    cJSON *nested = cJSON_Duplicate(value, 1);
    for (int index = last_depth(key); nested != NULL && index > depth; index--) {
        cJSON *holder = cJSON_CreateObject();
        if (holder == NULL || !cJSON_AddItemToObject(holder, segment_at(key, index), nested)) {
            cJSON_Delete(holder);
            cJSON_Delete(nested);
            return NULL;
        }
        nested = holder;
    }
    return nested;
}

static json_span interior_of(json_span object) {
    json_span interior = {object.start + 1, object.end - 1};
    return interior;
}

static json_span empty_span_at(size_t at) {
    json_span point = {at, at};
    return point;
}

static int is_blank(const char *text, size_t start, size_t end) {
    for (size_t index = start; index < end; index++) {
        if (text[index] != ' ' && text[index] != '\t' && text[index] != '\n' && text[index] != '\r') {
            return 0;
        }
    }
    return 1;
}

static size_t skip_indent(const char *text, size_t end, size_t at) {
    while (at < end && (text[at] == ' ' || text[at] == '\t')) {
        at++;
    }
    return at;
}

static int is_line_break(char character) {
    return character == '\n' || character == '\r';
}

/** What stands behind an object's last member: where its value ends, its comma if it has one, and its comments. */
typedef struct object_tail {
    size_t value_end;
    int has_comma;
    /** Past the comma, or the value without one. */
    size_t start;
    /** Past the comments that begin on the same line; start without one. */
    size_t comments_end;
    int ends_in_line_comment;
} object_tail;

static void read_tail_comments(const char *text, size_t end, object_tail *tail) {
    tail->comments_end = tail->start;
    tail->ends_in_line_comment = 0;
    for (;;) {
        size_t comment = skip_indent(text, end, tail->comments_end);
        size_t past = json_span_skip_comment(text, end, comment);
        if (past == comment) {
            return;
        }
        tail->comments_end = past;
        tail->ends_in_line_comment = text[comment + 1] == '/';
    }
}

/** The index just past the comma that follows a value ending at value_end inside object, or 0 when none does. */
static size_t comma_after(const char *text, json_span object, size_t value_end) {
    size_t next = json_span_skip_space(text, object.end - 1, value_end);
    return next < object.end - 1 && text[next] == ',' ? next + 1 : 0;
}

/** Reads what stands behind the last member; 0 for an object without one. */
static int read_tail(const char *text, json_span object, object_tail *tail) {
    json_members walk;
    json_member member;
    int any = 0;
    json_members_start(&walk, text, object.end, object);
    while (json_members_next(&walk, &member) == 1) {
        tail->value_end = member.value.end;
        any = 1;
    }
    if (any) {
        size_t past_comma = comma_after(text, object, tail->value_end);
        tail->has_comma = past_comma != 0;
        tail->start = past_comma != 0 ? past_comma : tail->value_end;
        read_tail_comments(text, object.end - 1, tail);
    }
    return any;
}

/**
 * Where a member goes into an object with none, every byte inside its braces kept: before the line
 * break that ends what is inside when there is one, so a comment line stays above the member and the
 * closing brace keeps its line; before the closing brace otherwise, or just after the opening one
 * when the member is written compact.
 */
static json_placement empty_object_point(const char *text, json_span object, const json_style *style,
                                         json_span *point) {
    json_span interior = interior_of(object);
    if (!style->multiline) {
        *point = empty_span_at(interior.start);
        return JSON_PLACED_ALONE;
    }
    size_t line_start = interior.end;
    while (line_start > interior.start && (text[line_start - 1] == ' ' || text[line_start - 1] == '\t')) {
        line_start--;
    }
    if (line_start > interior.start && text[line_start - 1] == '\n') {
        size_t at = line_start - 1;
        *point = empty_span_at(at > interior.start && text[at - 1] == '\r' ? at - 1 : at);
        return JSON_PLACED_ABOVE_CLOSING_LINE;
    }
    *point = empty_span_at(interior.end);
    return JSON_PLACED_ALONE;
}

/** What an added member's bytes replace, how they are written, and whether the replaced comments go before them, comma first. */
typedef struct insertion {
    json_span replaced;
    json_placement placement;
    int moves_comma;
} insertion;

/**
 * The comments behind the last member stay with it, so the new one goes after them. A line comment would take a comma behind
 * it in, so there the comma goes before the comment.
 */
static insertion insertion_after(const object_tail *tail, const json_style *style) {
    insertion made = {empty_span_at(tail->comments_end),
                      tail->has_comma ? JSON_PLACED_AFTER_TRAILING_COMMA : JSON_PLACED_AFTER_MEMBER, 0};
    if (tail->ends_in_line_comment && !style->multiline) {
        made.replaced = empty_span_at(tail->start);
    } else if (tail->ends_in_line_comment && !tail->has_comma) {
        made.replaced.start = tail->value_end;
        made.placement = JSON_PLACED_ABOVE_CLOSING_LINE;
        made.moves_comma = 1;
    }
    return made;
}

static int splice_behind_comments(const char *text, size_t length, json_span comments, const char *member,
                                  size_t member_length, json_edit_text *edited) {
    size_t kept = comments.end - comments.start;
    char *inserted = spisor_memory_allocate(1 + kept + member_length);
    if (inserted == NULL) {
        return 0;
    }
    inserted[0] = ',';
    memcpy(inserted + 1, text + comments.start, kept);
    memcpy(inserted + 1 + kept, member, member_length);
    int done = splice(text, length, comments, inserted, 1 + kept + member_length, edited);
    spisor_memory_release(inserted);
    return done;
}

static int insert_member(const char *text, size_t length, json_span root, json_span object, const char *name,
                         const cJSON *value, json_edit_text *edited) {
    json_style style = json_style_of(text, root, object);
    object_tail tail;
    insertion made = {{0, 0}, JSON_PLACED_ALONE, 0};
    if (read_tail(text, object, &tail)) {
        made = insertion_after(&tail, &style);
    } else {
        made.placement = empty_object_point(text, object, &style, &made.replaced);
    }
    size_t member_length = 0;
    char *member = json_style_member_text(&style, made.placement, name, value, &member_length);
    int done = member != NULL &&
               (made.moves_comma ? splice_behind_comments(text, length, made.replaced, member, member_length, edited)
                                 : splice(text, length, made.replaced, member, member_length, edited));
    spisor_memory_release(member);
    return done;
}

static int replace_with_value(const char *text, size_t length, json_span root, json_span object, json_span replaced,
                              const cJSON *value, json_edit_text *edited) {
    json_style style = json_style_of(text, root, object);
    size_t value_length = 0;
    char *written = json_style_value_text(&style, value, &value_length);
    int done = written != NULL && splice(text, length, replaced, written, value_length, edited);
    spisor_memory_release(written);
    return done;
}

static json_edit_outcome done_or_out_of_memory(int done) {
    return done ? JSON_EDIT_DONE : JSON_EDIT_OUT_OF_MEMORY;
}

json_edit_outcome json_edit_set(const char *text, size_t length, const cJSON *key, const cJSON *value,
                                json_edit_text *edited) {
    json_span root;
    if (!document_root(text, length, &root)) {
        return JSON_EDIT_MALFORMED;
    }
    json_span object = root;
    for (int depth = 0; depth <= last_depth(key); depth++) {
        member_place place = {0};
        place_answer answer = locate_member(text, object, segment_at(key, depth), &place);
        if (answer == PLACE_MALFORMED || answer == PLACE_OUT_OF_MEMORY) {
            return answer == PLACE_MALFORMED ? JSON_EDIT_MALFORMED : JSON_EDIT_OUT_OF_MEMORY;
        }
        if (answer == PLACE_ABSENT) {
            cJSON *nested = nested_value(key, depth, value);
            int done = nested != NULL && insert_member(text, length, root, object, segment_at(key, depth), nested,
                                                       edited);
            cJSON_Delete(nested);
            return done_or_out_of_memory(done);
        }
        if (depth == last_depth(key)) {
            return done_or_out_of_memory(
                replace_with_value(text, length, root, object, place.found.value, value, edited));
        }
        if (!is_object(text, place.found.value)) {
            return JSON_EDIT_MALFORMED;
        }
        object = place.found.value;
    }
    return JSON_EDIT_MALFORMED;
}

/** The bytes a removal takes: the member with its comma behind it, or the comma before it apart. In the order of the text. */
typedef struct removed_bytes {
    json_span comma_before;
    json_span member;
    json_span comma_behind;
} removed_bytes;

static size_t blanks_before(const char *text, size_t start, size_t at) {
    while (at > start && is_blank(text, at - 1, at)) {
        at--;
    }
    return at;
}

/** The comma that ends just before past_comma, with the blanks between it and what stands before it from start on. */
static json_span comma_span(const char *text, size_t start, size_t past_comma) {
    json_span comma = {past_comma - 1, past_comma};
    size_t blanks = blanks_before(text, start, comma.start);
    comma.start = blanks == start ? start : comma.start;
    return comma;
}

/** Whether the bytes from start to end are the end of a line comment, so that only a line break may follow them. */
static int ends_in_line_comment(const char *text, size_t start, size_t end) {
    size_t index = start;
    while (index < end) {
        size_t past = json_span_skip_comment(text, end, index);
        if (past >= end) {
            return text[index + 1] == '/';
        }
        index = past == index ? index + 1 : past;
    }
    return 0;
}

/** Past the last comment that starts between start and end; start without one. */
static size_t past_comments(const char *text, size_t start, size_t end) {
    size_t past = start;
    size_t index = start;
    while (index < end) {
        size_t behind = json_span_skip_comment(text, end, index);
        past = behind > index ? behind : past;
        index = behind > index ? behind : index + 1;
    }
    return past;
}

/**
 * Takes the blanks before a member with it, with its line break. They stay, and those behind it go, where a comment behind
 * the member then has the line to itself, and where a line comment before it would take in what follows.
 */
static void take_blanks(const char *text, json_span object, size_t before, size_t *start, size_t *end) {
    json_span interior = interior_of(object);
    size_t blanks = blanks_before(text, past_comments(text, before, *start), *start);
    size_t next = skip_indent(text, interior.end, *end);
    int is_followed = next < object.end && !is_line_break(text[next]);
    int is_comment = json_span_skip_comment(text, interior.end, next) > next;
    int had_own_line = memchr(text + blanks, '\n', *start - blanks) != NULL;
    if (is_followed && ((had_own_line && is_comment) || ends_in_line_comment(text, before, blanks))) {
        *end = next;
    } else {
        *start = blanks;
    }
}

/** A first member leaves its place to what follows it. */
static void take_blanks_behind(const char *text, json_span object, size_t *end) {
    size_t interior_end = interior_of(object).end;
    while (*end < interior_end && is_blank(text, *end, *end + 1)) {
        ++*end;
    }
}

static int is_all_there_is(const char *text, json_span interior, json_span member, json_span comma) {
    size_t behind = comma.end > member.end ? comma.end : member.end;
    return is_blank(text, interior.start, member.start) && is_blank(text, member.end, comma.start) &&
           is_blank(text, behind, interior.end);
}

static removed_bytes bytes_removed_with(const char *text, json_span object, const member_place *place) {
    json_span interior = interior_of(object);
    size_t before = place->has_previous ? place->previous.value.end : interior.start;
    size_t past_comma = comma_after(text, object, place->found.value.end);
    removed_bytes removed = {empty_span_at(before), {place->found.key.start, place->found.value.end},
                             empty_span_at(place->found.value.end)};
    if (past_comma != 0) {
        removed.comma_behind = comma_span(text, place->found.value.end, past_comma);
    } else if (place->has_previous) {
        removed.comma_before = comma_span(text, before, comma_after(text, object, before));
        before = removed.comma_before.end;
    }
    if (!place->has_previous && !place->has_next &&
        is_all_there_is(text, interior, removed.member, removed.comma_behind)) {
        removed.member = interior;
        removed.comma_behind = empty_span_at(interior.end);
        return removed;
    }
    int is_one_piece = removed.comma_behind.start == removed.member.end;
    size_t *end = is_one_piece ? &removed.comma_behind.end : &removed.member.end;
    if (!place->has_previous && place->has_next) {
        take_blanks_behind(text, object, end);
    } else {
        if (place->has_previous && past_comma != 0) {
            before = comma_after(text, object, before);
        }
        take_blanks(text, object, before, &removed.member.start, end);
    }
    return removed;
}

/** text without the removed bytes; edited's splice covers them and what stays between. */
static int without_bytes(const char *text, size_t length, const removed_bytes *removed, json_edit_text *edited) {
    json_span whole = {removed->comma_before.end > removed->comma_before.start ? removed->comma_before.start
                                                                               : removed->member.start,
                       removed->comma_behind.end};
    json_span kept[2] = {{removed->comma_before.end, removed->member.start},
                         {removed->member.end, removed->comma_behind.start}};
    kept[0].start = whole.start == removed->member.start ? whole.start : kept[0].start;
    size_t first = kept[0].end - kept[0].start;
    size_t second = kept[1].end - kept[1].start;
    char *between = spisor_memory_allocate(first + second + 1);
    if (between == NULL) {
        return 0;
    }
    memcpy(between, text + kept[0].start, first);
    memcpy(between + first, text + kept[1].start, second);
    int done = splice(text, length, whole, between, first + second, edited);
    spisor_memory_release(between);
    return done;
}

typedef enum removal { REMOVAL_MALFORMED, REMOVAL_OUT_OF_MEMORY, REMOVAL_DONE, REMOVAL_KEPT, REMOVAL_ABSENT } removal;

/** Removes the member at depth, an object one only when it is empty; KEPT when it is not, ABSENT when missing. */
static removal remove_one(const json_edit_text *current, const cJSON *key, int depth, int only_if_empty,
                          json_edit_text *edited) {
    json_span root;
    json_span object;
    if (!document_root(current->bytes, current->length, &root)) {
        return REMOVAL_MALFORMED;
    }
    place_answer reached = locate_object(current->bytes, root, key, depth, &object);
    member_place place = {0};
    place_answer answer =
        reached == PLACE_FOUND ? locate_member(current->bytes, object, segment_at(key, depth), &place) : reached;
    if (answer == PLACE_MALFORMED || answer == PLACE_OUT_OF_MEMORY) {
        return answer == PLACE_MALFORMED ? REMOVAL_MALFORMED : REMOVAL_OUT_OF_MEMORY;
    }
    if (answer == PLACE_ABSENT) {
        return REMOVAL_ABSENT;
    }
    if (only_if_empty && !json_edit_is_empty_object(current->bytes + place.found.value.start,
                                                    place.found.value.end - place.found.value.start)) {
        return REMOVAL_KEPT;
    }
    removed_bytes removed = bytes_removed_with(current->bytes, object, &place);
    return without_bytes(current->bytes, current->length, &removed, edited) ? REMOVAL_DONE : REMOVAL_OUT_OF_MEMORY;
}

json_edit_outcome json_edit_remove(const char *text, size_t length, const cJSON *key, int created_from,
                                   json_edit_text *edited) {
    json_edit_text current = {NULL, 0, {0, 0, 0}};
    json_span root;
    if (!document_root(text, length, &root)) {
        return JSON_EDIT_MALFORMED;
    }
    if (!copy_of(text, length, &current)) {
        return JSON_EDIT_OUT_OF_MEMORY;
    }
    for (int depth = last_depth(key); depth >= created_from && depth >= 0; depth--) {
        json_edit_text next = {NULL, 0, {0, 0, 0}};
        removal removed = remove_one(&current, key, depth, depth != last_depth(key), &next);
        if (removed == REMOVAL_MALFORMED || removed == REMOVAL_OUT_OF_MEMORY) {
            spisor_memory_release(current.bytes);
            return removed == REMOVAL_MALFORMED ? JSON_EDIT_MALFORMED : JSON_EDIT_OUT_OF_MEMORY;
        }
        if (removed == REMOVAL_KEPT) {
            break;
        }
        if (removed == REMOVAL_ABSENT) {
            continue;
        }
        spisor_memory_release(current.bytes);
        current = next;
    }
    *edited = current;
    return JSON_EDIT_DONE;
}

int json_edit_find_value(const char *text, size_t length, const cJSON *key, json_span *value) {
    json_span root;
    json_span object;
    member_place place = {0};
    if (!document_root(text, length, &root) ||
        locate_object(text, root, key, last_depth(key), &object) != PLACE_FOUND ||
        locate_member(text, object, segment_at(key, last_depth(key)), &place) != PLACE_FOUND) {
        return 0;
    }
    *value = place.found.value;
    return 1;
}

json_edit_outcome json_edit_replace_value(const char *text, size_t length, const cJSON *key, const char *value_text,
                                          size_t value_length, json_edit_text *edited) {
    json_span value;
    if (!json_edit_find_value(text, length, key, &value)) {
        return JSON_EDIT_MALFORMED;
    }
    return splice(text, length, value, value_text, value_length, edited) ? JSON_EDIT_DONE : JSON_EDIT_OUT_OF_MEMORY;
}

int json_edit_is_empty_object(const char *text, size_t length) {
    json_span root;
    return document_root(text, length, &root) && is_blank(text, 0, root.start) &&
           is_blank(text, root.start + 1, root.end - 1) && is_blank(text, root.end, length);
}

int json_edit_splice_text(const char *text, size_t length, size_t at, size_t removed_length, const char *inserted,
                          size_t inserted_length, json_edit_text *edited) {
    if (at > length || removed_length > length - at) {
        return 0;
    }
    json_span removed = {at, at + removed_length};
    return splice(text, length, removed, inserted, inserted_length, edited);
}

int json_edit_new_document(const cJSON *key, const cJSON *value, json_edit_text *created) {
    cJSON *document = nested_value(key, -1, value);
    char *pretty = document == NULL ? NULL : spisor_json_stringify_pretty(document);
    cJSON_Delete(document);
    if (pretty == NULL) {
        return 0;
    }
    json_span end = {strlen(pretty), strlen(pretty)};
    int done = splice(pretty, strlen(pretty), end, "\n", 1, created);
    spisor_memory_release(pretty);
    return done;
}
