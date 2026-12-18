CC ?= gcc
RISCV_CC ?= riscv64-linux-gnu-gcc
TDL_SDK_ROOT ?= /opt/tdl_sdk
CVI_MPI_ROOT ?= /opt/cvi_mpi
CVIRUNTIME_ROOT ?= /opt/cviruntime

CFLAGS_COMMON = -std=c11 -O2 -Wall -Wextra -pthread -D_POSIX_C_SOURCE=200809L -Iinclude -Ithird_party/cjson
CORE_SRCS = src/cs_common.c src/cs_crypto.c src/cs_tracker.c src/cs_yolo_post.c \
            src/cs_store.c src/cs_store_detect.c src/cs_ws_hub.c src/cs_pipeline.c \
            src/cs_jpeg_sw.c src/cs_http_handlers.c src/cs_http_server.c third_party/cjson/cJSON.c
SG2002_SRCS = $(CORE_SRCS) src/cs_sg2002_cvi.c

.PHONY: all test sg2002-objs sg2002-bin clean

all: build/chicksight-backend

build:
	mkdir -p build

build/chicksight-backend: $(CORE_SRCS) src/main.c | build
	$(CC) $(CFLAGS_COMMON) -DCHICKSIGHT_SG2002_TDL=0 -DCHICKSIGHT_USE_LIBCURL=1 \
		$(CORE_SRCS) src/main.c -o $@ -lm -lpthread -lcurl

build/chicksight_unit_tests: $(CORE_SRCS) tests/test_unit.c | build
	$(CC) $(CFLAGS_COMMON) -DCHICKSIGHT_SG2002_TDL=0 -DCHICKSIGHT_USE_LIBCURL=1 \
		$(CORE_SRCS) tests/test_unit.c -o $@ -lm -lpthread -lcurl

test: build/chicksight-backend build/chicksight_unit_tests
	./build/chicksight_unit_tests
	python3 tests/test_e2e_contract.py ./build/chicksight-backend

# Verify RISC-V SG2002 cross-compilation against official Sophgo CVI Runtime / TDL SDK / CVI MPI headers
sg2002-objs: | build
	mkdir -p build/sg2002_objs
	@for f in $(SG2002_SRCS) src/main.c; do \
		obj="build/sg2002_objs/$$(basename $$f .c).o"; \
		$(RISCV_CC) $(CFLAGS_COMMON) -march=rv64gc -mabi=lp64d -fsigned-char \
			-DCHICKSIGHT_SG2002_TDL=1 -DCHICKSIGHT_TDL_DLOPEN=0 \
			-DCHICKSIGHT_HAS_CVIRUNTIME=1 -DCHICKSIGHT_HAS_TDL=1 -D__CV181X__ -DCHICKSIGHT_USE_LIBCURL=0 \
			-I$(CVIRUNTIME_ROOT)/include \
			-I$(TDL_SDK_ROOT)/include/c_apis -I$(TDL_SDK_ROOT)/include \
			-I$(CVI_MPI_ROOT)/include -I$(CVI_MPI_ROOT)/include/linux \
			-c $$f -o $$obj || exit 1; \
	done
	@echo "RISC-V SG2002 CVI+TDL+VPSS objects compiled cleanly!"

# Link a standalone RISC-V binary using runtime dlopen binding to target libvpss.so / libcviruntime.so / optional libtdl_core.so
sg2002-bin: | build
	$(RISCV_CC) $(CFLAGS_COMMON) -march=rv64gc -mabi=lp64d -fsigned-char \
		-DCHICKSIGHT_SG2002_TDL=1 -DCHICKSIGHT_TDL_DLOPEN=1 \
		-DCHICKSIGHT_HAS_CVIRUNTIME=1 -DCHICKSIGHT_HAS_TDL=1 -D__CV181X__ -DCHICKSIGHT_USE_LIBCURL=0 \
		-I$(CVIRUNTIME_ROOT)/include \
		-I$(TDL_SDK_ROOT)/include/c_apis -I$(TDL_SDK_ROOT)/include \
		-I$(CVI_MPI_ROOT)/include -I$(CVI_MPI_ROOT)/include/linux \
		$(SG2002_SRCS) src/main.c -o build/chicksight-backend-riscv64 -lm -lpthread -ldl
	@echo "RISC-V SG2002 binary linked cleanly: build/chicksight-backend-riscv64"

clean:
	rm -rf build
