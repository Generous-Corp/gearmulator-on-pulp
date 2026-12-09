# MB87126::term against the plain statement of its rule, over every selector word.
add_executable(mb87126_term_test term_test.cpp)
set_property(TARGET mb87126_term_test PROPERTY FOLDER "Ronaldo")
target_link_libraries(mb87126_term_test PRIVATE mb87126_002)
target_include_directories(mb87126_term_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME mb87126_term_test COMMAND mb87126_term_test)
