#ifndef RUNTIME_INSTALL_BY_ID_H
#define RUNTIME_INSTALL_BY_ID_H

#include <stddef.h>

#include "cJSON.h"
#include "spisor/status.h"

/** Takes an installed answer into `taken`: OK, or OUT_OF_MEMORY to stop the install before it deploys. */
typedef spisor_status (*runtime_install_by_id_taker)(const cJSON *answer, void *taken);

/**
 * What install's byId installs: the plugin id names, found from its `at` places, into cache, deployed into
 * plugin_directory; version, accept_rewrite and accept_number are NULL when not known, and every text given is not
 * empty.
 */
typedef struct runtime_install_by_id_request {
    const char *id;
    const char *const *at;
    size_t at_count;
    const char *cache;
    const char *plugin_directory;
    const char *version;
    const char *accept_rewrite;
    const char *accept_number;
} runtime_install_by_id_request;

/**
 * install's byId: resolves the repo the id names through naula from its `at` places to its true tip, installs the
 * plugin into cache from a release the homes serving that tip offer, deploys it into the plugin directory under the
 * name the true tip states, and answers {id, name, fullName, homes, verdicts, releaseHome, trueTip, version, commit,
 * sha256, cacheProblem?, soleOffer?, unwitnessed?, firstContact?}. name is the true tip's, homes the places admitted at
 * it, verdicts naula's verdict on every home it weighed as [{home, admitted, code, detail}], releaseHome the one the
 * release was read from and fullName its owner/name, commit the whole commit the index states for the version, sha256
 * the digest of the release index, cacheProblem why naula could not keep the true tip in the cache, soleOffer true when
 * two or more homes serving the true tip publish a release index and only one offers the version, unwitnessed true when
 * no other home serving the true tip could witness the release's commit, and firstContact true when the cache folder
 * showed no record of these at places before this install. version is the highest latest the indexes state when
 * omitted. A local id is refused: it has no home to install from.
 *
 * @implNote Every admitted home is equal, so the release index of every home serving the true tip is read; a stale,
 * diverged, unheard or off-line home is never read, and a copy or a fork is never admitted. A release is bound to the
 * history: the version comes first, the one asked for or else the highest `latest` across the indexes, by the catalog's
 * version ordering, and only the homes whose index offers it take part, so a lagging mirror neither downgrades nor
 * blocks it. They must state one whole commit for it and list the same files, or the install is refused as
 * releases-disagree; every home serving the true tip must say the true tip holds that commit, the offering one
 * included, which catches an honest mistake, or the install is refused naming the home that did not; only another home
 * witnesses it, since no home vouches for its own release, so with no other such home the answer says unwitnessed; and
 * no home offering the version is a refusal naming it. Each index is the weivel-index.json asset of that home's latest
 * release, which its provider reads by number, so a name taken in between cannot substitute it. Each file the index
 * lists is checked against the index's digest by cache.install, relative to the address the release offers the index
 * at, and a file url that leaves the index's own directory is refused as any catalog's is.
 *
 * What this does not close: a release is bound to a commit, never to what was built from it, so a home serving the true
 * tip that uploads a malicious build of a version's commit is installed. A binding is about the commit, not the bytes:
 * a release only one home publishes for a commit is that home's build. Closing that needs signed or reproducible
 * builds.
 *
 * naula keeps the true tip under the cache's identities, where a later install starts. A rewritten history installs
 * nothing and answers {id, recordedTip, offeredTip, needsRewriteAcceptance: true} unless acceptRewrite names the
 * offered tip; accounts whose numbers the records disagree on install nothing and answer {id, disputes: [{account,
 * recordedNumber, offeredNumber, accept}], needsNumberAcceptance: true} unless acceptNumber lists each one's accept
 * text. A refusal that is neither wins.
 *
 * Hands an installed answer to `take` before the plugin is deployed, the last write, so OUT_OF_MEMORY never follows
 * a deploy; NULL with no refusal when `take` runs out of memory.
 */
cJSON *runtime_install_by_id(const runtime_install_by_id_request *install, runtime_install_by_id_taker take,
                             void *taken, cJSON **refusal);

#endif
