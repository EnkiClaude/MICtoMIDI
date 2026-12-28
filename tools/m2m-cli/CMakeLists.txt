# m2m-cli: offline WAV -> MIDI + metrics, scenario generation and regression
# gating. See docs/m2m-cli.md.

file(GLOB M2M_CLI_SOURCES CONFIGURE_DEPENDS *.cpp)
add_executable(m2m-cli ${M2M_CLI_SOURCES})
target_link_libraries(m2m-cli PRIVATE m2m_testsupport mictomidi_core)
m2m_enable_warnings(m2m-cli)

# Smoke tests through ctest when the test suite is enabled too.
if(M2M_BUILD_TESTS)
    add_test(NAME m2m_cli_scenarios COMMAND m2m-cli scenarios)
    add_test(NAME m2m_cli_eval_trigger_smoke
             COMMAND m2m-cli eval --mode trigger --scenarios level_bursts)
    add_test(NAME m2m_cli_gen_and_run
             COMMAND ${CMAKE_COMMAND}
                     -DCLI=$<TARGET_FILE:m2m-cli>
                     -DOUT=${CMAKE_CURRENT_BINARY_DIR}/smoke
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/SmokeTest.cmake)
    # CPU benchmark (informational; only checks that it runs and the output
    # is the same on every repeat).
    add_test(NAME m2m_cli_bench_smoke
             COMMAND m2m-cli bench --blocks 128 --repeat 2 --scenarios vibrato,kick_only)
    # Key detection (Listen for key) on generated melodies with known keys.
    add_test(NAME m2m_cli_key_detect
             COMMAND ${CMAKE_COMMAND}
                     -DCLI=$<TARGET_FILE:m2m-cli>
                     -DOUT=${CMAKE_CURRENT_BINARY_DIR}/key
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/KeyTest.cmake)

    # Metric regression gates (PLAN.md section 9): exit code 4 on a regression.
    # Deterministic: no wall-clock metric is gated.
    add_test(NAME m2m_cli_gate_melody
             COMMAND m2m-cli eval --mode melody --baseline ${PROJECT_SOURCE_DIR}/tests/baselines/melody.json)
    # Note lock: scored with a 100 ms onset window (Lock trades note-on
    # latency for the right note; see docs/m2m-cli.md).
    add_test(NAME m2m_cli_gate_melody_lock
             COMMAND m2m-cli eval --mode melody --set follow=lock --tolerance-ms 100
                     --baseline ${PROJECT_SOURCE_DIR}/tests/baselines/melody_lock.json)
    # Pitch bend must not change the notes: the same baselines hold with it on.
    add_test(NAME m2m_cli_gate_melody_bend
             COMMAND m2m-cli eval --mode melody --set bend=on --baseline ${PROJECT_SOURCE_DIR}/tests/baselines/melody.json)
    add_test(NAME m2m_cli_gate_melody_lock_bend
             COMMAND m2m-cli eval --mode melody --set follow=lock --set bend=on --set bendRange=12 --tolerance-ms 100
                     --baseline ${PROJECT_SOURCE_DIR}/tests/baselines/melody_lock.json)
    # Bend mode Hold and the vibrato amount do not change the notes either.
    add_test(NAME m2m_cli_gate_melody_lock_bend_hold
             COMMAND m2m-cli eval --mode melody --set follow=lock --set bend=on --set bendMode=hold --set bendVibrato=0.5
                     --tolerance-ms 100 --baseline ${PROJECT_SOURCE_DIR}/tests/baselines/melody_lock.json)
    add_test(NAME m2m_cli_gate_melody_bend_vibrato0
             COMMAND m2m-cli eval --mode melody --set bend=on --set bendVibrato=0
                     --baseline ${PROJECT_SOURCE_DIR}/tests/baselines/melody.json)
    # Bend signal: Hold keeps the bend centred on held notes with vibrato and
    # drift (Note lock: one note per tone); vibrato 0 % flattens the vibrato
    # (Follow 100 %: ~32 / 25 ct RMS on vibrato / tremolo_vibrato; 0 %: ~13 / 12,
    # mostly the first vibrato cycle, before it is found).
    add_test(NAME m2m_cli_gate_bend_hold_centred
             COMMAND m2m-cli eval --mode melody --scenarios vibrato,tremolo_vibrato,wide_vibrato_buildup,pitch_drift,sustained_notes,voice_formants
                     --set follow=lock --set bend=on --set bendMode=hold --tolerance-ms 100 --max-bend-rms-cents 1)
    add_test(NAME m2m_cli_gate_bend_vibrato0
             COMMAND m2m-cli eval --mode melody --scenarios vibrato,tremolo_vibrato
                     --set follow=lock --set bend=on --set bendVibrato=0 --tolerance-ms 100 --max-bend-rms-cents 16)
    # Real-take corpus gate (tests/corpus/takes/README.md): only when at
    # least one take has a truth.json, so an empty corpus keeps CI green.
    file(GLOB M2M_CORPUS_TRUTHS CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/corpus/takes/*/truth.json")
    if(M2M_CORPUS_TRUTHS)
        set(M2M_CORPUS_BASELINE "${PROJECT_SOURCE_DIR}/tests/baselines/corpus.json")
        if(EXISTS "${M2M_CORPUS_BASELINE}")
            add_test(NAME m2m_cli_gate_corpus
                     COMMAND m2m-cli corpus ${PROJECT_SOURCE_DIR}/tests/corpus/takes --baseline ${M2M_CORPUS_BASELINE})
        else()
            message(WARNING "tests/corpus/takes has takes but no tests/baselines/corpus.json: "
                            "running the corpus without a gate (see tests/corpus/takes/README.md)")
            add_test(NAME m2m_cli_gate_corpus COMMAND m2m-cli corpus ${PROJECT_SOURCE_DIR}/tests/corpus/takes)
        endif()
    endif()
    add_test(NAME m2m_cli_gate_beatbox
             COMMAND m2m-cli eval --mode beatbox --baseline ${PROJECT_SOURCE_DIR}/tests/baselines/beatbox.json)
endif()
