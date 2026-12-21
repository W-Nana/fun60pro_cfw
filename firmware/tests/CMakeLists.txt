# 主機端原生 C 單元測試（透過 CTest 執行）

add_executable(test_hall test_hall.c)
target_link_libraries(test_hall PRIVATE cfw_core cfw_warnings)
add_test(NAME core.hall COMMAND test_hall)

add_executable(test_keymap test_keymap.c)
target_link_libraries(test_keymap PRIVATE cfw_core cfw_warnings)
add_test(NAME core.keymap COMMAND test_keymap)

add_executable(test_rgb test_rgb.c)
target_link_libraries(test_rgb PRIVATE cfw_core cfw_warnings)
add_test(NAME core.rgb COMMAND test_rgb)

add_executable(test_storage test_storage.c)
target_link_libraries(test_storage PRIVATE cfw_core cfw_warnings)
add_test(NAME core.storage COMMAND test_storage)

add_executable(test_wootility test_wootility.c)
target_link_libraries(test_wootility PRIVATE cfw_core cfw_warnings)
add_test(NAME core.wootility COMMAND test_wootility)
