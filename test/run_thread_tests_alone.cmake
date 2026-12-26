# Read by ctest once it knows the tests (this file is one of the directory's TEST_INCLUDE_FILES).
#
# The tests named Threads.* keep several processors busy on purpose. ctest runs each of them with no other test
# beside it, so that `ctest -j` does not let them take the time the other tests are measured by.
foreach (test_name IN LISTS super_modbus_tests_found)
    if (test_name MATCHES "^Threads\\.")
        set_tests_properties("${test_name}" PROPERTIES RUN_SERIAL TRUE)
    endif ()
endforeach ()
