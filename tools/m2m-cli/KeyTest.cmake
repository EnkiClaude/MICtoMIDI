# ctest script: key detection on generated melody scenarios (WAV files, as a
# user would run it, and scenario names) with their known keys, the report,
# and the exit codes. Invoked with -DCLI=<m2m-cli> -DOUT=<dir>.

function(run_cli expected_rc)
    execute_process(COMMAND ${CLI} ${ARGN} RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL expected_rc)
        message(FATAL_ERROR "m2m-cli ${ARGN}\nexpected exit ${expected_rc}, got ${rc}\n${out}\n${err}")
    endif()
    message(STATUS "${out}")
endfunction()

file(REMOVE_RECURSE ${OUT})

# Generated WAVs (16-bit, like a recording) with their known keys.
run_cli(0 gen major_scale_legato --out ${OUT} --format pcm16)
run_cli(0 gen unsteady_melody_detached --out ${OUT} --format pcm16)
run_cli(0 key ${OUT}/major_scale_legato.wav --expect-key "C major" --report ${OUT}/key.json)
run_cli(0 key ${OUT}/unsteady_melody_detached.wav --expect-key C --block 64)
if(NOT EXISTS ${OUT}/key.json)
    message(FATAL_ERROR "missing report ${OUT}/key.json")
endif()
file(READ ${OUT}/key.json report)
if(NOT report MATCHES "\"key\": \"C major\"")
    message(FATAL_ERROR "report does not name C major:\n${report}")
endif()

# Scenario names directly; the unsteady sustained phrase (A C E D B F) is in A minor.
run_cli(0 key unsteady_sustained --expect-key "A minor")
# Transposed output does not move the key (the unsnapped sung pitch is used).
run_cli(0 key unsteady_melody_detached --set transpose=5 --expect-key "C major")

# Exit codes: wrong key 6, bad key 2, missing input 1.
run_cli(6 key major_scale_legato --expect-key "F# minor")
run_cli(2 key major_scale_legato --expect-key "H major")
run_cli(1 key ${OUT}/does_not_exist.wav)
