# QuickJS-ng 0.18.0 (MIT, see LICENSE): a small JavaScript engine. Runs YouTube's player code to solve the stream
# URL cipher of signed-in manifests (youtube/JsEngine, Max quality). Vendored unchanged from
# https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.18.0.tar.gz
# (SHA-256 28bcd89aa3683fd2a946537e5ce3f11cc46b5cbf3383c7561aaef3df5ff9f1dd); only the engine's sources (no libc
# module, no tools or tests).
add_library(quickjs_ng STATIC quickjs.c libregexp.c libunicode.c dtoa.c)
target_include_directories(quickjs_ng PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(quickjs_ng PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_compile_definitions(quickjs_ng PRIVATE _GNU_SOURCE)
if(WIN32)
    target_compile_definitions(quickjs_ng PRIVATE WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
    if(ST_XP)
        # Windows XP: 5.01 (no condition variables: cutils.h builds with JS_HAVE_THREADS 0, see the ST_XP there), no C11
        # atomics (clang's 64-bit ones want libatomic, which the XP sysroot has not), and the engine's JS Worker /
        # Atomics objects - which the app never uses, it only runs YouTube's cipher code - are left out.
        target_compile_definitions(quickjs_ng PRIVATE _WIN32_WINNT=0x0501 WINVER=0x0501 ST_XP=1 __STDC_NO_ATOMICS__)
    endif()
else()
    target_link_libraries(quickjs_ng PUBLIC m)
endif()
target_compile_options(quickjs_ng PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/W0 /experimental:c11atomics,-w>)
