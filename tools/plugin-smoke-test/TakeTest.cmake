# ctest script: record takes through the plugin code (m2m_take_test), then
# replay them with m2m-cli and run the corpus gate on them.
# Invoked with -DTAKE_TEST=<m2m_take_test> -DCLI=<m2m-cli> -DOUT=<dir>.

function(run expected_rc)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    message("${out}${err}")
    if(NOT rc EQUAL expected_rc)
        message(FATAL_ERROR "${ARGN}\nexpected exit ${expected_rc}, got ${rc}")
    endif()
endfunction()

file(REMOVE_RECURSE ${OUT})
run(0 ${TAKE_TEST} ${OUT})

foreach(take melody bend beatbox modeswitch)
    # The offline engine must reproduce exactly what the plugin sent.
    run(0 ${CLI} take ${OUT}/${take} --expect-identical --report ${OUT}/${take}.report.json)
    foreach(f replay.mid)
        if(NOT EXISTS ${OUT}/${take}/${f})
            message(FATAL_ERROR "missing ${OUT}/${take}/${f}")
        endif()
    endforeach()
    # Ground truth pre-filled from the detected MIDI; refuses to overwrite.
    run(0 ${CLI} take ${OUT}/${take} --write-truth)
    run(2 ${CLI} take ${OUT}/${take} --write-truth)
    # With truth.json the replay is scored (perfect against its own MIDI).
    run(0 ${CLI} take ${OUT}/${take} --report ${OUT}/${take}.scored.json)
    file(READ ${OUT}/${take}.scored.json scored)
    if(NOT scored MATCHES "\"f1\": 1[,\n]")
        message(FATAL_ERROR "${take}: replay scored against its own truth is not F1 = 1")
    endif()
endforeach()

# A take whose detected MIDI differs from the replay is reported (exit 5).
file(COPY ${OUT}/melody DESTINATION ${OUT}/broken)
file(READ ${OUT}/broken/melody/detected_events.csv csv)
string(REGEX REPLACE "\n([0-9]+),on," "\n1,on," csv "${csv}")
file(WRITE ${OUT}/broken/melody/detected_events.csv "${csv}")
run(5 ${CLI} take ${OUT}/broken/melody --expect-identical)
file(REMOVE_RECURSE ${OUT}/broken)

# Corpus gate over the takes (all have truth.json now).
run(0 ${CLI} corpus ${OUT} --write-baseline ${OUT}/corpus-baseline.json --report ${OUT}/corpus.json)
run(0 ${CLI} corpus ${OUT} --baseline ${OUT}/corpus-baseline.json)
# A wrong truth note fails the gate (exit 4).
file(READ ${OUT}/beatbox/truth.json truth)
string(REGEX REPLACE "\"note\": 36" "\"note\": 49" truth "${truth}")
file(WRITE ${OUT}/beatbox/truth.json "${truth}")
run(4 ${CLI} corpus ${OUT} --baseline ${OUT}/corpus-baseline.json)
