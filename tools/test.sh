#!/bin/sh
set -eu
project_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build_dir="$project_dir/build-host"
mkdir -p "$build_dir"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_core/include" \
    "$project_dir/components/dpf_core/core.cpp" \
    "$project_dir/tests/core_tests.cpp" -o "$build_dir/core_tests"
"$build_dir/core_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/main" "$project_dir/tests/save_schedule_tests.cpp" \
    -o "$build_dir/save_schedule_tests"
"$build_dir/save_schedule_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/tests/stubs" -I"$project_dir/main" \
    "$project_dir/tests/display_lock_tests.cpp" -o "$build_dir/display_lock_tests"
"$build_dir/display_lock_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/main" "$project_dir/tests/orientation_tests.cpp" -o "$build_dir/orientation_tests"
"$build_dir/orientation_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_ble/include" \
    "$project_dir/components/dpf_ble/ble_model.cpp" \
    "$project_dir/tests/ble_model_tests.cpp" -o "$build_dir/ble_model_tests"
"$build_dir/ble_model_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_ble/include" -I"$project_dir/main" \
    "$project_dir/tests/ble_report_tests.cpp" -o "$build_dir/ble_report_tests"
"$build_dir/ble_report_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/tests/ble_stubs" -I"$project_dir/components/dpf_ble/include" -I"$project_dir/components/dpf_elm/include" -I"$project_dir/components/dpf_ecu/include" -I"$project_dir/components/dpf_core/include" \
    "$project_dir/tests/ble_backend_tests.cpp" "$project_dir/components/dpf_ble/ble_model.cpp" "$project_dir/components/dpf_elm/elm.cpp" "$project_dir/components/dpf_ecu/ecu_probe.cpp" "$project_dir/components/dpf_ecu/live_reader.cpp" "$project_dir/components/dpf_core/core.cpp" \
    -o "$build_dir/ble_backend_tests"
"$build_dir/ble_backend_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_prefs/include" \
    "$project_dir/components/dpf_prefs/preferences.cpp" "$project_dir/tests/preferences_tests.cpp" \
    -o "$build_dir/preferences_tests"
"$build_dir/preferences_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_elm/include" \
    "$project_dir/components/dpf_elm/elm.cpp" "$project_dir/tests/elm_tests.cpp" \
    -o "$build_dir/elm_tests"
"$build_dir/elm_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_core/include" -I"$project_dir/components/dpf_audio/include" \
    -I"$project_dir/components/dpf_prefs/include" \
    "$project_dir/components/dpf_audio/sound_policy.cpp" "$project_dir/tests/sound_policy_tests.cpp" \
    -o "$build_dir/sound_policy_tests"
"$build_dir/sound_policy_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    -fno-exceptions -fno-rtti -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/main" "$project_dir/tests/bench_input_tests.cpp" \
    -o "$build_dir/bench_input_tests"
"$build_dir/bench_input_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
    -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_input/include" "$project_dir/components/dpf_input/key_policy.cpp" \
    "$project_dir/tests/key_policy_tests.cpp" -o "$build_dir/key_policy_tests"
"$build_dir/key_policy_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
    -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/main" -I"$project_dir/components/dpf_core/include" \
    "$project_dir/components/dpf_core/core.cpp" "$project_dir/tests/field_state_tests.cpp" -o "$build_dir/field_state_tests"
"$build_dir/field_state_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
    -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/main" -I"$project_dir/components/dpf_ble/include" -I"$project_dir/components/dpf_ecu/include" -I"$project_dir/components/dpf_elm/include" \
    "$project_dir/tests/adapter_profile_tests.cpp" -o "$build_dir/adapter_profile_tests"
"$build_dir/adapter_profile_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
    -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$project_dir/main" -I"$project_dir/components/dpf_ble/include" -I"$project_dir/components/dpf_ecu/include" -I"$project_dir/components/dpf_elm/include" \
    "$project_dir/tests/adapter_result_schedule_tests.cpp" -o "$build_dir/adapter_result_schedule_tests"
"$build_dir/adapter_result_schedule_tests"
for test in ecu_probe ecu_report; do
    "${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
        -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
        -I"$project_dir/main" -I"$project_dir/components/dpf_ecu/include" -I"$project_dir/components/dpf_elm/include" \
        "$project_dir/components/dpf_ecu/ecu_probe.cpp" "$project_dir/components/dpf_elm/elm.cpp" \
        "$project_dir/tests/${test}_tests.cpp" -o "$build_dir/${test}_tests"
    "$build_dir/${test}_tests"
done
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
    -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_ecu/include" -I"$project_dir/components/dpf_elm/include" -I"$project_dir/components/dpf_core/include" \
    "$project_dir/components/dpf_ecu/ecu_probe.cpp" "$project_dir/components/dpf_ecu/live_reader.cpp" \
    "$project_dir/components/dpf_elm/elm.cpp" "$project_dir/components/dpf_core/core.cpp" \
    "$project_dir/tests/live_reader_tests.cpp" -o "$build_dir/live_reader_tests"
"$build_dir/live_reader_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
    -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_power/include" "$project_dir/components/dpf_power/battery.cpp" \
    "$project_dir/tests/battery_tests.cpp" -o "$build_dir/battery_tests"
"$build_dir/battery_tests"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
    -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_power/include" "$project_dir/components/dpf_power/power_policy.cpp" \
    "$project_dir/tests/power_policy_tests.cpp" -o "$build_dir/power_policy_tests"
"$build_dir/power_policy_tests"
for test in panel_profile display_reveal power_journal; do
    "${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
        -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
        -I"$project_dir/main" "$project_dir/tests/${test}_tests.cpp" -o "$build_dir/${test}_tests"
    "$build_dir/${test}_tests"
done

"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
    -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -I"$project_dir/components/dpf_ecu/include" -I"$project_dir/components/dpf_elm/include" -I"$project_dir/components/dpf_core/include" \
    "$project_dir/components/dpf_ecu/regen_log.cpp" "$project_dir/components/dpf_ecu/ecu_probe.cpp" \
    "$project_dir/components/dpf_elm/elm.cpp" "$project_dir/components/dpf_core/core.cpp" \
    "$project_dir/tests/regen_log_tests.cpp" -o "$build_dir/regen_log_tests"
"$build_dir/regen_log_tests"

"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti \
    -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -I"$project_dir/tests/regen_stubs" -I"$project_dir/main" -I"$project_dir/components/dpf_ecu/include" \
    -I"$project_dir/components/dpf_elm/include" -I"$project_dir/components/dpf_core/include" \
    "$project_dir/main/regen_raw_store.cpp" "$project_dir/components/dpf_ecu/regen_log.cpp" \
    "$project_dir/components/dpf_ecu/ecu_probe.cpp" "$project_dir/components/dpf_elm/elm.cpp" \
    "$project_dir/components/dpf_core/core.cpp" "$project_dir/tests/regen_raw_store_tests.cpp" \
    -o "$build_dir/regen_raw_store_tests"
"$build_dir/regen_raw_store_tests"
PYTHONDONTWRITEBYTECODE=1 python3 "$project_dir/tests/regen_export_tests.py"

PYTHONDONTWRITEBYTECODE=1 python3 "$project_dir/tests/regen_analyze_tests.py"
