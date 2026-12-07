cmake_minimum_required(VERSION 3.20)

project(lang_parser_c VERSION 1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

find_package(BISON 3.8 REQUIRED)
find_package(FLEX 2.6 REQUIRED)

set(GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GENERATED_DIR}")

BISON_TARGET(
    LanguageParser
    "${CMAKE_CURRENT_SOURCE_DIR}/grammar/parser.y"
    "${GENERATED_DIR}/parser.c"
    DEFINES_FILE "${GENERATED_DIR}/parser.h"
)

FLEX_TARGET(
    LanguageLexer
    "${CMAKE_CURRENT_SOURCE_DIR}/grammar/lexer.l"
    "${GENERATED_DIR}/lexer.c"
)

ADD_FLEX_BISON_DEPENDENCY(LanguageLexer LanguageParser)

add_library(language_parser STATIC
    src/ast.c
    src/errors.c
    src/parser_api.c
    ${BISON_LanguageParser_OUTPUTS}
    ${FLEX_LanguageLexer_OUTPUTS}
)
target_include_directories(language_parser PUBLIC include "${GENERATED_DIR}")
target_compile_options(language_parser PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(language_parser PUBLIC m)

add_library(cfg_analysis STATIC src/cfg.c)
target_include_directories(cfg_analysis PUBLIC include)
target_link_libraries(cfg_analysis PUBLIC language_parser)
target_compile_options(cfg_analysis PRIVATE -Wall -Wextra -Wpedantic)

add_library(code_generation STATIC src/codegen.c)
target_include_directories(code_generation PUBLIC include)
target_link_libraries(code_generation PUBLIC cfg_analysis)
target_compile_options(code_generation PRIVATE -Wall -Wextra -Wpedantic)

add_executable(parser_demo src/main.c)
target_link_libraries(parser_demo PRIVATE language_parser)
target_compile_options(parser_demo PRIVATE -Wall -Wextra -Wpedantic)

add_executable(cfg_demo src/cfg_main.c)
target_link_libraries(cfg_demo PRIVATE cfg_analysis language_parser)
target_compile_options(cfg_demo PRIVATE -Wall -Wextra -Wpedantic)

add_executable(compiler_demo src/compiler_main.c)
target_link_libraries(compiler_demo PRIVATE code_generation cfg_analysis language_parser)
target_compile_options(compiler_demo PRIVATE -Wall -Wextra -Wpedantic)

install(TARGETS parser_demo cfg_demo compiler_demo)
install(FILES vm/lang.target.pdsl DESTINATION share/lang_parser_c/vm)
