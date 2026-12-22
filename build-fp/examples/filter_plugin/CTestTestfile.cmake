# CMake generated Testfile for 
# Source directory: /home/connor/ember-lang-plugin/examples/filter_plugin
# Build directory: /home/connor/ember-lang-plugin/build-fp/examples/filter_plugin
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(fp_aot_equal "/home/connor/ember-lang-plugin/build-fp/examples/filter_plugin/fp_aot_equal" "/home/connor/ember-lang-plugin/examples/filters" "60000")
set_tests_properties(fp_aot_equal PROPERTIES  TIMEOUT "300" _BACKTRACE_TRIPLES "/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;46;add_test;/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;0;")
add_test(fp_unit "/home/connor/ember-lang-plugin/build-fp/examples/filter_plugin/fp_unit")
set_tests_properties(fp_unit PROPERTIES  _BACKTRACE_TRIPLES "/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;102;add_test;/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;0;")
add_test(fp_presets "/home/connor/ember-lang-plugin/build-fp/examples/filter_plugin/fp_preset_test")
set_tests_properties(fp_presets PROPERTIES  TIMEOUT "900" _BACKTRACE_TRIPLES "/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;109;add_test;/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;0;")
add_test(fp_ui "/home/connor/ember-lang-plugin/build-fp/examples/filter_plugin/fp_ui_test")
set_tests_properties(fp_ui PROPERTIES  TIMEOUT "300" _BACKTRACE_TRIPLES "/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;117;add_test;/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;0;")
add_test(fp_curve "/home/connor/ember-lang-plugin/build-fp/examples/filter_plugin/fp_curve_test")
set_tests_properties(fp_curve PROPERTIES  TIMEOUT "300" _BACKTRACE_TRIPLES "/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;127;add_test;/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;0;")
add_test(fp_host "/home/connor/ember-lang-plugin/build-fp/examples/filter_plugin/plugin_host" "/home/connor/ember-lang-plugin/build-fp/VST3/Cinderbox.vst3/Contents/x86_64-linux/Cinderbox.so" "--out" "/home/connor/ember-lang-plugin/build-fp/fp_pictures" "--scripts" "/home/connor/ember-lang-plugin/examples/filters" "--golden" "/home/connor/ember-lang-plugin/examples/filter_plugin/params.golden" "--hash-file" "/home/connor/ember-lang-plugin/build-fp/fp_pictures/hashes.txt")
set_tests_properties(fp_host PROPERTIES  TIMEOUT "600" _BACKTRACE_TRIPLES "/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;158;add_test;/home/connor/ember-lang-plugin/examples/filter_plugin/CMakeLists.txt;0;")
