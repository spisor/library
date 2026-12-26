# Fails unless weivel-describe writes TEXT from HEADERS, given its OPTIONS, line breaks aside: a contract another library
# answers is kept here as header and text, and each of its makers reads only one of the two. WORK takes what is written.

execute_process(COMMAND ${DESCRIBE} --text ${WORK} ${OPTIONS} ${HEADERS} RESULT_VARIABLE described)
if(NOT described EQUAL 0)
    message(FATAL_ERROR "${DESCRIBE} could not describe ${HEADERS}")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files --ignore-eol ${WORK} ${TEXT} RESULT_VARIABLE differs)
if(NOT differs EQUAL 0)
    message(FATAL_ERROR "${TEXT} is not what its header says: write it again with weivel-describe, or take both from the "
        "library that answers the contract. What the header says stands in ${WORK}")
endif()
