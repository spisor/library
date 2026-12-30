#include "http_fault.h"

#include <stdio.h>
#include <string.h>

#define TEXT_SIZE 1024
#define PART_SIZE 512
#define PLACE_SIZE 64


typedef struct fault_text {
    unsigned fault;
    const char *text;
} fault_text;

static const fault_text CERTIFICATE_TEXTS[] = {
    {DOWNLOAD_CERTIFICATE_UNTRUSTED, "comes from an issuer this system does not trust"},
    {DOWNLOAD_CERTIFICATE_OUT_OF_DATE, "has expired or is not valid yet"},
    {DOWNLOAD_CERTIFICATE_OF_ANOTHER_NAME, "is for another name"},
    {DOWNLOAD_CERTIFICATE_UNACCEPTABLE, "was not accepted"},
};

void runtime_http_fault_keep(runtime_http_fault *fault, const download_answer *answer) {
    fault->certificate_faults = (unsigned)answer->certificate_faults;
    fault->proxy_fault = (download_proxy_fault)answer->proxy_fault;
    fault->proxy_source = (download_proxy_source)answer->proxy_source;
    memcpy(fault->proxy_variable, answer->proxy_variable, sizeof fault->proxy_variable);
    memcpy(fault->proxy, answer->proxy, sizeof fault->proxy);
}

static void write_certificate_faults(unsigned faults, char *text, size_t size) {
    size_t length = 0;
    text[0] = '\0';
    for (size_t index = 0; index < sizeof CERTIFICATE_TEXTS / sizeof *CERTIFICATE_TEXTS; index++) {
        if ((faults & CERTIFICATE_TEXTS[index].fault) != 0) {
            snprintf(text + length, size - length, "%s%s", length == 0 ? "" : " and ", CERTIFICATE_TEXTS[index].text);
            length = strlen(text);
        }
    }
}

static const char *certificate_fix(unsigned faults) {
    if (faults == DOWNLOAD_CERTIFICATE_UNTRUSTED) {
        return "check that the certificate is this server's own; if it is and you trust its issuer, install the "
               "issuer's certificate in the system's certificate store";
    }
    if ((faults & DOWNLOAD_CERTIFICATE_UNTRUSTED) != 0) {
        return "check the host's name and this machine's date, or ask whoever runs that server to correct the "
               "certificate; trusting its issuer would not be enough";
    }
    if (faults == DOWNLOAD_CERTIFICATE_OUT_OF_DATE) {
        return "check this machine's date, or ask whoever runs that server to renew the certificate";
    }
    return "check the host's name, or ask whoever runs that server to correct the certificate";
}

/** @implNote The certificate may be an https proxy's own, which intisy/download does not tell apart. */
static spisor_status refuse_certificate(const runtime_http_fault *fault, const char *origin, spisor_refusal *refusal) {
    char faults[PART_SIZE];
    char detail[TEXT_SIZE];
    write_certificate_faults(fault->certificate_faults, faults, sizeof faults);
    snprintf(detail, sizeof detail, "no answer was taken from %s: the certificate it was reached with %s", origin,
             faults);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, certificate_fix(fault->certificate_faults));
}

/** Where the proxy is named, to follow "the proxy named "; the variable's name when one names it. */
static void write_place(const runtime_http_fault *fault, char *place, size_t size) {
    if (fault->is_routed) {
        snprintf(place, size, "by the plugin that routes requests");
    } else if (fault->proxy_source == DOWNLOAD_PROXY_FROM_VARIABLE) {
        snprintf(place, size, "in the variable %s", fault->proxy_variable);
    } else if (fault->proxy_source == DOWNLOAD_PROXY_FROM_SYSTEM) {
        snprintf(place, size, "in the system's settings");
    } else {
        snprintf(place, size, "by the request");
    }
}

static const char *proxy_reason(download_proxy_fault fault) {
    switch (fault) {
    case DOWNLOAD_PROXY_UNUSABLE:
        return "cannot be used";
    case DOWNLOAD_PROXY_NOT_REACHED:
        return "was not reached";
    case DOWNLOAD_PROXY_WANTS_SIGN_IN:
        return "wants a user and a password it accepts";
    default:
        return "refused to carry the request there";
    }
}

/** @implNote The system's settings hold no login a request could send, so it goes into the variable instead. */
static void write_sign_in_fix(const runtime_http_fault *fault, const char *place, char *fix, size_t size) {
    int names_variable = fault->proxy_source == DOWNLOAD_PROXY_FROM_VARIABLE;
    if (fault->proxy_source == DOWNLOAD_PROXY_FROM_REQUEST) {
        snprintf(fix, size, "correct the user and the password of the proxy named %s", place);
        return;
    }
    snprintf(fix, size,
             "set the variable %s to http://user:password@host:port, with @, :, / and %% in the two written as %%40, "
             "%%3A, %%2F and %%25",
             names_variable ? fault->proxy_variable : "HTTPS_PROXY");
}

static void write_proxy_fix(const runtime_http_fault *fault, const char *place, char *fix, size_t size) {
    switch (fault->proxy_fault) {
    case DOWNLOAD_PROXY_UNUSABLE:
        snprintf(fix, size, "correct the proxy named %s to one as http://host:port, or name none there", place);
        return;
    case DOWNLOAD_PROXY_NOT_REACHED:
        snprintf(fix, size, "check the network and the proxy named %s, then try again", place);
        return;
    case DOWNLOAD_PROXY_WANTS_SIGN_IN:
        write_sign_in_fix(fault, place, fix, size);
        return;
    default:
        snprintf(fix, size, "check that the proxy named %s lets this machine reach that host", place);
    }
}

static spisor_status refuse_proxy(const runtime_http_fault *fault, const char *origin, spisor_refusal *refusal) {
    char place[PLACE_SIZE];
    char detail[TEXT_SIZE];
    char fix[PART_SIZE];
    int tells_address = !fault->is_routed && fault->proxy[0] != '\0';
    write_place(fault, place, sizeof place);
    write_proxy_fix(fault, place, fix, sizeof fix);
    snprintf(detail, sizeof detail, "%s was not reached: the proxy %s%snamed %s%s %s", origin,
             tells_address ? fault->proxy : "", tells_address ? ", " : "", place, tells_address ? "," : "",
             proxy_reason(fault->proxy_fault));
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
}

spisor_status runtime_http_fault_refuse(const runtime_http_fault *fault, const char *origin, spisor_refusal *refusal) {
    if (fault->proxy_fault != 0) {
        return refuse_proxy(fault, origin, refusal);
    }
    return fault->certificate_faults != 0 ? refuse_certificate(fault, origin, refusal) : SPISOR_NONE;
}
