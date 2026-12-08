# PikaPython v1.14.0 (MIT licence), vendored under pikapython/.
#
# Nothing below pikapython/ is edited by hand. pikascript-core/ is the v1.14.0
# kernel, pikascript-api/ and pikascript-lib/ are produced by PikaPython's own
# package tool from pikapython/requestment.txt. To move to a newer release, bump
# the three version pins there and re-run the tool (see README.md); this file
# does not change.
#
# Only pika_config.h and this file belong to rts-link.

set(pika_root "${CMAKE_CURRENT_LIST_DIR}/pikapython")

file(GLOB_RECURSE pikapython_sources
    "${pika_root}/pikascript-core/*.c"
    "${pika_root}/pikascript-api/*.c"
    "${pika_root}/pikascript-lib/*.c"
)

idf_component_register(
    SRCS ${pikapython_sources}
    INCLUDE_DIRS
        "."
        "${pika_root}/pikascript-core"
        "${pika_root}/pikascript-api"
        "${pika_root}/pikascript-lib/PikaStdLib"
        "${pika_root}/pikascript-lib/time"
)

# Upstream is not warning clean, and the parser/VM rely on char arithmetic that
# -Wchar-subscripts would flag thousands of times. -Wincompatible-pointer-types
# and -Wint-conversion became errors in GCC 14; PikaObj.c uses unprototyped
# function pointers that trip both.
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-char-subscripts
    -Wno-maybe-uninitialized
    -Wno-format
    -Wno-sign-compare
    -Wno-unused-variable
    -Wno-unused-but-set-variable
    -Wno-incompatible-pointer-types
    -Wno-int-conversion
    -Wno-error=compare-distinct-pointer-types
)

# Consumers include PikaPlatform.h too and must see the same configuration,
# otherwise PIKA_STACK_BUFF_SIZE and friends would differ per translation unit.
target_compile_definitions(${COMPONENT_LIB} PUBLIC PIKA_CONFIG_ENABLE)
