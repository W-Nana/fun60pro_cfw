# 主機端原生 C 單元測試（透過 CTest 執行）

add_executable(test_hall test_hall.c)
target_link_libraries(test_hall PRIVATE cfw_core cfw_warnings)
add_test(NAME core.hall COMMAND test_hall)

add_executable(test_wootility test_wootility.c)
target_link_libraries(test_wootility PRIVATE cfw_core cfw_warnings)
add_test(NAME core.wootility COMMAND test_wootility)
