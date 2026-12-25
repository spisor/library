# Lays out a fresh home for one bindings test under BASE: a registered loader `test-host` whose settings enable the
# plugins PLUGINS names (comma separated, each a folder of PLUGIN_SOURCES holding its plugin.json), each installed as
# version 1.0.0 with a placeholder entry, its application settings file holding its report path, a local catalog
# listing each plugin as written in typescript and typescript-host as the language-host item that runs it, and
# the record of what is in use, which has typescript-host boot the copy of RUNTIME and DECLARATION it places in BASE/rt.

foreach(required BASE PLUGINS PLUGIN_SOURCES RUNTIME DECLARATION)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "home.cmake needs -D${required}")
    endif()
endforeach()

file(REMOVE_RECURSE "${BASE}")
string(REPLACE "," ";" plugin_ids "${PLUGINS}")
get_filename_component(runtime_name "${RUNTIME}" NAME)

file(COPY "${RUNTIME}" DESTINATION "${BASE}/rt")
file(COPY "${DECLARATION}" DESTINATION "${BASE}/rt")
file(MAKE_DIRECTORY "${BASE}/user" "${BASE}/portable" "${BASE}/secrets")

file(WRITE "${BASE}/state/hosts/test-host.json"
    "{\"id\": \"test-host\", \"kind\": \"host\", \"version\": \"1.0.0\", \"home\": \"${BASE}/application\"}")

set(enabled "")
set(held "")
# What tells an installed version from another one of that number: the hash over its files, none of which is listed
# here.
string(SHA256 content_of_nothing "")
foreach(id IN LISTS plugin_ids)
    set(bundle "${BASE}/cache/bundles/${id}/1.0.0")
    file(COPY "${PLUGIN_SOURCES}/${id}/plugin.json" DESTINATION "${bundle}")
    file(WRITE "${bundle}/index.js" "export default {};\n")
    file(WRITE "${bundle}/.stored.json" "{\"files\": {}}")
    file(WRITE "${BASE}/application/config/${id}.json" "{\"report\": \"${BASE}/${id}-report.txt\"}")
    list(APPEND enabled "\"${id}\": {\"enabled\": true}")
    list(APPEND held "\"${id}\": {\"version\": \"1.0.0\", \"content\": \"${content_of_nothing}\"}")
endforeach()
list(JOIN enabled ", " enabled)
list(JOIN held ", " held)
file(WRITE "${BASE}/cache/hosts/spisor-host.json"
    "{\"libraries\": {}, \"hosts\": {\"typescript-host\": {\"host\": \"2.0.0\", \"libraries\": {"
    "\"runtime\": {\"version\": \"0.2.0\", \"directory\": \"${BASE}/rt\", "
    "\"binary\": \"${BASE}/rt/${runtime_name}\"}}}}, "
    "\"items\": {${held}}}")
string(CONCAT listed "\"typescript-host\": {\"kind\": \"language-host\", \"language\": \"typescript\", \"runtime\": \"javascript\", "
    "\"latest\": \"2.0.0\", \"versions\": {\"2.0.0\": {\"files\": {}}}}")
foreach(id IN LISTS plugin_ids)
    string(APPEND listed ", \"${id}\": {\"kind\": \"plugin\", \"language\": \"typescript\", \"latest\": \"1.0.0\", "
        "\"versions\": {\"1.0.0\": {\"files\": {}}}}")
endforeach()
file(WRITE "${BASE}/catalog/index.json" "{\"format\": 2, \"items\": {${listed}}}")
file(WRITE "${BASE}/application/config/settings.json"
    "{\"plugins\": {${enabled}}, "
    "\"catalog\": {\"sources\": [{\"kind\": \"local\", \"path\": \"${BASE}/catalog/index.json\"}]}}")
