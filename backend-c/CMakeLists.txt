cmake_minimum_required(VERSION 3.16)
project(chicksight_c_backend LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(CHICKSIGHT_SG2002_TDL "Enable Sophgo SG2002 VPSS + CVI/TDL (.cvimodel) hardware pipeline" OFF)
option(CHICKSIGHT_TDL_DLOPEN "Dynamically resolve libvpss/libcviruntime/libtdl_core at runtime via dlopen" ON)
option(CHICKSIGHT_USE_LIBCURL "Enable libcurl HTTPS client for Gemini /api/ai/analyze" ON)
option(CHICKSIGHT_BUILD_TESTS "Build pure-C unit tests" ON)
option(CHICKSIGHT_OBJ_ONLY "Compile SG2002 C translation units without target shared library link" OFF)
option(CHICKSIGHT_REQUIRE_VI_ISP "Fail configure if SG2002 VI/ISP camera self-init headers are missing" OFF)

set(TDL_SDK_ROOT "/opt/tdl_sdk" CACHE PATH "Path to Sophgo tdl_sdk")
set(CVI_MPI_ROOT "/opt/cvi_mpi" CACHE PATH "Path to Sophgo cvi_mpi")
set(CVIRUNTIME_ROOT "/opt/cviruntime" CACHE PATH "Path to Sophgo cviruntime")
set(SG2002_SYSROOT "" CACHE PATH "Path to SG2002 target sysroot/lib directory")

set(CORE_SOURCES
    src/cs_common.c
    src/cs_crypto.c
    src/cs_tracker.c
    src/cs_yolo_post.c
    src/cs_store.c
    src/cs_store_detect.c
    src/cs_ws_hub.c
    src/cs_pipeline.c
    src/cs_jpeg_sw.c
    src/cs_http_handlers.c
    src/cs_http_server.c
    third_party/cjson/cJSON.c
)

if(CHICKSIGHT_SG2002_TDL)
    list(APPEND CORE_SOURCES src/cs_sg2002_cvi.c src/cs_sg2002_cam.c)
    if(CHICKSIGHT_TDL_DLOPEN AND CMAKE_SYSTEM_PROCESSOR MATCHES "riscv")
        list(APPEND CORE_SOURCES src/cs_sg2002_atomics.c)
        set_source_files_properties(src/cs_sg2002_atomics.c PROPERTIES COMPILE_OPTIONS "-fno-builtin")
    endif()
endif()

add_library(chicksight_core OBJECT ${CORE_SOURCES})
target_include_directories(chicksight_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cjson
)

target_compile_options(chicksight_core PRIVATE -Wall -Wextra -Wshadow -pthread)
target_compile_definitions(chicksight_core PUBLIC _POSIX_C_SOURCE=200809L)

if(CHICKSIGHT_SG2002_TDL)
    target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_SG2002_TDL=1 __CV181X__)
    if(CHICKSIGHT_TDL_DLOPEN)
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_TDL_DLOPEN=1)
    else()
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_TDL_DLOPEN=0)
    endif()

    if(EXISTS "${CVIRUNTIME_ROOT}/include/cviruntime.h")
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_HAS_CVIRUNTIME=1)
        target_include_directories(chicksight_core PUBLIC ${CVIRUNTIME_ROOT}/include)
        include(CheckStructHasMember)
        set(CMAKE_REQUIRED_INCLUDES "${CVIRUNTIME_ROOT}/include")
        check_struct_has_member("CVI_TENSOR" "zero_point" "cviruntime.h" HAVE_CVI_TENSOR_ZERO_POINT)
        if(HAVE_CVI_TENSOR_ZERO_POINT)
            target_compile_definitions(chicksight_core PUBLIC HAVE_CVI_TENSOR_ZERO_POINT=1)
        endif()
    else()
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_HAS_CVIRUNTIME=0)
    endif()

    if(EXISTS "${TDL_SDK_ROOT}/include/c_apis/tdl_sdk.h")
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_HAS_TDL=1)
        target_include_directories(chicksight_core PUBLIC
            ${TDL_SDK_ROOT}/include/c_apis
            ${TDL_SDK_ROOT}/include
        )
    else()
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_HAS_TDL=0)
    endif()

    function(cs_find_cvi_header_dir out_var header_name)
        set(_found "")
        foreach(_cand
            "${CVI_MPI_ROOT}/include/${header_name}"
            "${CVI_MPI_ROOT}/include/isp/cv181x/${header_name}"
            "${CVI_MPI_ROOT}/modules/isp/include/cv181x/${header_name}"
            "${CVI_MPI_ROOT}/modules/isp/cv181x/isp/inc/${header_name}"
            "${CVI_MPI_ROOT}/modules/isp/include/common/${header_name}"
            "${CVI_MPI_ROOT}/modules/bin/include/${header_name}"
            "${CVI_MPI_ROOT}/modules/vi/include/${header_name}"
        )
            if(EXISTS "${_cand}")
                get_filename_component(_found "${_cand}" DIRECTORY)
                break()
            endif()
        endforeach()
        if(NOT _found)
            file(GLOB_RECURSE _matches "${CVI_MPI_ROOT}/*/${header_name}")
            set(_fallback "")
            foreach(_m ${_matches})
                if(_m MATCHES "cv181x")
                    get_filename_component(_found "${_m}" DIRECTORY)
                    break()
                elseif(NOT _m MATCHES "(cv180x|cv182x|cv183x)" AND NOT _fallback)
                    get_filename_component(_fallback "${_m}" DIRECTORY)
                endif()
            endforeach()
            if(NOT _found AND _fallback)
                set(_found "${_fallback}")
            endif()
        endif()
        set(${out_var} "${_found}" PARENT_SCOPE)
    endfunction()

    target_include_directories(chicksight_core PUBLIC
        ${CVI_MPI_ROOT}/include
        ${CVI_MPI_ROOT}/include/linux
    )
    set(CS_VI_ISP_REQUIRED_HEADERS
        cvi_vi.h
        cvi_isp.h
        cvi_sns_ctrl.h
        cvi_ae.h
        cvi_awb.h
        cvi_comm_isp.h
    )
    set(CS_VI_ISP_EXTRA_DIRS "")
    set(CS_VI_ISP_MISSING "")
    foreach(_hdr ${CS_VI_ISP_REQUIRED_HEADERS})
        cs_find_cvi_header_dir(_hdr_dir "${_hdr}")
        if(_hdr_dir)
            list(APPEND CS_VI_ISP_EXTRA_DIRS "${_hdr_dir}")
        else()
            list(APPEND CS_VI_ISP_MISSING "${_hdr}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES CS_VI_ISP_EXTRA_DIRS)
    if(CS_VI_ISP_EXTRA_DIRS)
        target_include_directories(chicksight_core PUBLIC ${CS_VI_ISP_EXTRA_DIRS})
    endif()
    if(NOT CS_VI_ISP_MISSING)
        message(STATUS "SG2002 VI/ISP headers found (${CS_VI_ISP_EXTRA_DIRS}) -> CHICKSIGHT_HAS_VI_ISP=1")
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_HAS_VI_ISP=1)
    elseif(CHICKSIGHT_REQUIRE_VI_ISP)
        message(FATAL_ERROR "SG2002 VI/ISP headers missing under ${CVI_MPI_ROOT}: ${CS_VI_ISP_MISSING} (CHICKSIGHT_REQUIRE_VI_ISP=ON)")
    else()
        message(WARNING "SG2002 VI/ISP headers missing under ${CVI_MPI_ROOT}: ${CS_VI_ISP_MISSING} -> CHICKSIGHT_HAS_VI_ISP=0")
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_HAS_VI_ISP=0)
    endif()

    cs_find_cvi_header_dir(CS_BIN_INC_DIR "cvi_bin.h")
    if(CS_BIN_INC_DIR)
        message(STATUS "SG2002 CVI BIN header found at ${CS_BIN_INC_DIR} -> CHICKSIGHT_HAS_CVI_BIN=1")
        target_include_directories(chicksight_core PUBLIC "${CS_BIN_INC_DIR}")
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_HAS_CVI_BIN=1)
    else()
        message(STATUS "SG2002 cvi_bin.h not found -> CHICKSIGHT_HAS_CVI_BIN=0 (ISP PQ bin loading disabled)")
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_HAS_CVI_BIN=0)
    endif()
else()
    target_compile_definitions(chicksight_core PUBLIC
        CHICKSIGHT_SG2002_TDL=0 CHICKSIGHT_TDL_DLOPEN=0
        CHICKSIGHT_HAS_CVIRUNTIME=0 CHICKSIGHT_HAS_TDL=0
    )
endif()

if(CHICKSIGHT_USE_LIBCURL)
    find_package(CURL QUIET)
    if(CURL_FOUND)
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_USE_LIBCURL=1)
        target_include_directories(chicksight_core PUBLIC ${CURL_INCLUDE_DIRS})
    else()
        message(WARNING "libcurl not found; /api/ai/analyze HTTPS bridge disabled")
        target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_USE_LIBCURL=0)
    endif()
else()
    target_compile_definitions(chicksight_core PUBLIC CHICKSIGHT_USE_LIBCURL=0)
endif()

if(NOT CHICKSIGHT_OBJ_ONLY)
    add_executable(chicksight-backend src/main.c $<TARGET_OBJECTS:chicksight_core>)
    target_include_directories(chicksight-backend PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cjson
    )
    target_compile_options(chicksight-backend PRIVATE -Wall -Wextra -pthread)
    target_compile_definitions(chicksight-backend PRIVATE _POSIX_C_SOURCE=200809L)
    target_link_libraries(chicksight-backend PRIVATE m pthread)

    if(CHICKSIGHT_USE_LIBCURL AND CURL_FOUND)
        target_link_libraries(chicksight-backend PRIVATE ${CURL_LIBRARIES})
    endif()

    if(CHICKSIGHT_SG2002_TDL)
        if(CHICKSIGHT_TDL_DLOPEN)
            target_link_libraries(chicksight-backend PRIVATE dl)
            target_link_options(chicksight-backend PRIVATE -Wl,--export-dynamic)
        else()
            if(SG2002_SYSROOT)
                target_link_directories(chicksight-backend PRIVATE ${SG2002_SYSROOT}/lib ${SG2002_SYSROOT}/usr/lib)
            endif()
            target_link_libraries(chicksight-backend PRIVATE
                vpss sys vb vi venc cvikernel cviruntime cvimath dl
            )
            if(EXISTS "${TDL_SDK_ROOT}/include/c_apis/tdl_sdk.h")
                target_link_libraries(chicksight-backend PRIVATE tdl_core tdl_utils stdc++)
            endif()
        endif()
    endif()
endif()

if(CHICKSIGHT_BUILD_TESTS AND NOT CHICKSIGHT_OBJ_ONLY)
    enable_testing()
    add_executable(chicksight_unit_tests tests/test_unit.c $<TARGET_OBJECTS:chicksight_core>)
    target_include_directories(chicksight_unit_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cjson
    )
    target_compile_options(chicksight_unit_tests PRIVATE -Wall -Wextra -pthread)
    target_compile_definitions(chicksight_unit_tests PRIVATE _POSIX_C_SOURCE=200809L)
    target_link_libraries(chicksight_unit_tests PRIVATE m pthread)
    if(CHICKSIGHT_USE_LIBCURL AND CURL_FOUND)
        target_link_libraries(chicksight_unit_tests PRIVATE ${CURL_LIBRARIES})
    endif()
    add_test(NAME chicksight_unit_tests COMMAND chicksight_unit_tests)
endif()
