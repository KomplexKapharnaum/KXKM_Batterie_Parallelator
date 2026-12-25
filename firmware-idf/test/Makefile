# Host-compiled Unity tests for the ESP-IDF firmware.
#   make ci     full rebuild, every suite, both chemistry profiles
#   make all    every suite, default profile (incremental)
#   make frames rewrite frames/ble_frames_v1.json (BLE protocol change)

CC       ?= cc
CXX      ?= g++
CXXFLAGS  = -Wall -Wextra -DNATIVE_TEST -std=c++17
BUILD     = build

# ── Unity (pinned version and checksums) ──────────────────────────
UNITY_DIR = unity
UNITY_URL = https://raw.githubusercontent.com/ThrowTheSwitch/Unity/v2.6.1/src
UNITY_SHA_unity.h           = 9db174d3c2c6424fd35c0980c5941d124c5ebb0f48e8172f997a2aa9554b64ea
UNITY_SHA_unity.c           = b90e735a54cf3b3765ab6caa955d11a1488ee73d9c6152cdc98576c2d17cb871
UNITY_SHA_unity_internals.h = fcd8b3f6b412ac0ab599547eb8a30b6d7f3f0af77aab31f7a1822a2a8fc9a2b2
UNITY_FILES = unity.h unity.c unity_internals.h
UNITY_SRC = $(UNITY_DIR)/unity.c
UNITY_INC = -I$(UNITY_DIR)
SHA256   := $(shell command -v sha256sum >/dev/null 2>&1 && echo sha256sum || echo shasum -a 256)

SUITES = test_overcurrent test_security test_soh_features test_health_score test_snapshot test_rint \
         test_vedirect_parser test_victron_scan test_ble_victron test_victron_gatt test_ble_soh \
         test_config_labels test_i2c_bitbang test_ble_notify test_ble_frames
BINS     = $(addprefix $(BUILD)/,$(SUITES))
LIFEPO4  = $(BUILD)/test_overcurrent_lifepo4
RUN_BINS = $(BINS)

.PHONY: all ci run lifepo4 frames clean unity check_suites

all: run

# -B rebuilds every target, so an old build/ cannot give a stale green.
ci:
	$(MAKE) -B run RUN_BINS="$(BINS) $(LIFEPO4) $(VIC_LIFEPO4)"

# A test_* directory that is not listed in SUITES would be silently skipped.
check_suites:
	@for d in test_*/; do \
		case " $(SUITES) " in *" $${d%/} "*) ;; *) echo "suite not listed in SUITES: $${d%/}"; exit 1;; esac; \
	done

# Downloads what is missing, then verifies all three files on every build.
unity:
	@mkdir -p $(UNITY_DIR)
	@$(foreach f,$(UNITY_FILES),if [ ! -f $(UNITY_DIR)/$(f) ]; then \
		echo "Downloading $(f)"; \
		curl -fsSL $(UNITY_URL)/$(f) -o $(UNITY_DIR)/$(f).tmp && mv $(UNITY_DIR)/$(f).tmp $(UNITY_DIR)/$(f) || exit 1; \
	fi; \
	echo "$(UNITY_SHA_$(f))  $(UNITY_DIR)/$(f)" | $(SHA256) -c - >/dev/null || \
		{ echo "Unity checksum mismatch: $(UNITY_DIR)/$(f)"; exit 1; };)

# Every binary depends on every source, header, stub and Kconfig: coarse, but
# an incremental build cannot keep a stale binary.
ALL_DEPS = Makefile $(wildcard \
	../components/*/*.cpp ../components/*/*.c ../components/*/include/*.h ../components/*/Kconfig \
	test_*/main/*.cpp test_*/main/*.h test_*/main/*.inc \
	test_overcurrent/stubs/*.h test_overcurrent/stubs/*/*.h stubs_io/*.h stubs_io/*/*.h)

$(BINS) $(LIFEPO4): $(ALL_DEPS) | unity

COMPONENTS = types config ina237 protection tca9535 rint soh i2c i2c_bitbang i2c_hotplug climate display \
             vedirect ble ble_victron ble_victron_gatt ble_victron_scan
COMP_INC = $(foreach c,$(COMPONENTS),-I../components/bmu_$(c)/include)

# The CONFIG_BMU_* values come from the real Kconfig files.
OC_GEN = $(BUILD)/overcurrent
$(OC_GEN)/bmu_kconfig.h: ../components/bmu_config/Kconfig ../components/bmu_rint/Kconfig
	@mkdir -p $(OC_GEN)
	awk '$$1=="choice" {c=1} $$1=="endchoice" {c=0} $$1=="config" {n=$$2} \
	     $$1=="default" && c && $$2 ~ /^[A-Z]/ {print "#ifndef BMU_TEST_CHOIX_FORCE\n#define CONFIG_" $$2 " 1\n#endif"} \
	     $$1=="default" && n!="" && $$2 ~ /^[0-9]+$$/ { \
	         if ($$3=="if") print "#if defined(CONFIG_" $$4 ")\n#define CONFIG_" n " " $$2 "\n#endif"; \
	         else {print "#define CONFIG_" n " " $$2; n=""} }' $^ > $@

BASE_INC = -Itest_overcurrent/stubs -I$(OC_GEN) $(COMP_INC)
OC_FLAGS = -DCONFIG_BMU_I2C_BB_ENABLED=1 -DCONFIG_BMU_I2C_HOTPLUG_INTERVAL_S=10 \
	-DCONFIG_BMU_I2C_HOTPLUG_STACK_SIZE=3072 -DCONFIG_BMU_I2C_HOTPLUG_TASK_PRIORITY=3 \
	-Wno-missing-field-initializers

# ── Protection harness: real drivers, protection and hotplug ─────
OC_PROD = ../components/bmu_i2c/bmu_i2c.cpp \
          ../components/bmu_climate/bmu_climate.cpp \
          ../components/bmu_rint/bmu_rint.cpp \
          ../components/bmu_ina237/bmu_ina237.cpp \
          ../components/bmu_tca9535/bmu_tca9535.cpp \
          ../components/bmu_protection/bmu_battery_manager.cpp \
          ../components/bmu_i2c_hotplug/bmu_i2c_hotplug.cpp \
          ../components/bmu_protection/bmu_protection_store.cpp \
          ../components/bmu_protection/bmu_protection.cpp
OC_SRC = test_overcurrent/main/test_overcurrent.cpp $(OC_PROD)

# The same suite with the other chemistry profile (the default is Kconfig's).
lifepo4: $(LIFEPO4)
	./$(LIFEPO4)

$(LIFEPO4): EXTRA_CXXFLAGS += -DBMU_TEST_CHOIX_FORCE -DCONFIG_BMU_CHEMISTRY_LIFEPO4_8S=1

$(BUILD)/test_overcurrent $(LIFEPO4): $(OC_GEN)/bmu_kconfig.h
	$(CXX) $(CXXFLAGS) $(EXTRA_CXXFLAGS) $(OC_FLAGS) $(UNITY_INC) $(BASE_INC) -o $@ $(OC_SRC) $(UNITY_SRC)

# Suites that include the harness.
$(BUILD)/test_health_score $(BUILD)/test_snapshot: $(BUILD)/%: $(OC_GEN)/bmu_kconfig.h
	$(CXX) $(CXXFLAGS) $(OC_FLAGS) $(UNITY_INC) $(BASE_INC) -o $@ $*/main/$*.cpp $(OC_PROD) $(UNITY_SRC)

# test_rint includes bmu_rint.cpp itself.
$(BUILD)/test_rint: $(OC_GEN)/bmu_kconfig.h
	$(CXX) $(CXXFLAGS) $(OC_FLAGS) $(UNITY_INC) $(BASE_INC) -o $@ test_rint/main/test_rint.cpp \
		$(filter-out %/bmu_rint.cpp,$(OC_PROD)) $(UNITY_SRC)

# ── Pure headers ─────────────────────────────────────────────────
$(BUILD)/test_security:
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(UNITY_INC) -I../components/bmu_types/include -I../components/bmu_ble/include \
		-I../components/bmu_display/include -o $@ test_security/main/test_security.cpp $(UNITY_SRC)

# SOH model inputs against the reference produced from scripts/ml.
$(BUILD)/test_soh_features:
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(EXTRA_CXXFLAGS) $(UNITY_INC) -I../components/bmu_soh/include -o $@ \
		test_soh_features/main/test_soh_features.cpp $(UNITY_SRC)

# ── Interface components (each test includes the component source) ──
# Sanitizers: these parse bytes that come from a radio, a serial line or a file.
SAN = -g -fsanitize=address,undefined -fno-sanitize-recover=all
IO_SUITES = test_vedirect_parser test_victron_scan test_ble_victron test_victron_gatt test_ble_soh \
            test_config_labels
$(addprefix $(BUILD)/,$(IO_SUITES)): $(BUILD)/%: $(OC_GEN)/bmu_kconfig.h
	$(CXX) $(CXXFLAGS) $(SAN) -Wno-missing-field-initializers -Wno-unused-parameter -DTEST_OUT_DIR='"$(BUILD)"' $(UNITY_INC) \
		-Istubs_io $(BASE_INC) -o $@ $*/main/$*.cpp $(UNITY_SRC)

# ── BLE services: production files compiled one by one ───────────
BLE_DEFS = -DCONFIG_BMU_BLE_ENABLED=1 -DCONFIG_BMU_BLE_SOH_ENABLED=1 -DCONFIG_BMU_RINT_ENABLED=1 \
	-DCONFIG_BMU_BLE_RINT_MIN_INTERVAL_S=10 -DCONFIG_BMU_VICTRON_GATT_ENABLED=1 \
	-DCONFIG_BMU_VIC_SCAN_ENABLED=1 -DCONFIG_BMU_VIC_SCAN_MAX_DEVICES=8 -DCONFIG_APP_PROJECT_VER='"2.0.0"'
BLE_PROD = ../components/bmu_ble/bmu_ble_battery_svc.cpp \
           ../components/bmu_ble/bmu_ble_system_svc.cpp \
           ../components/bmu_ble/bmu_ble_control_svc.cpp \
           ../components/bmu_ble/bmu_ble_park_svc.cpp \
           ../components/bmu_ble_victron_gatt/bmu_ble_victron_gatt.cpp
BLE_SUITES = test_ble_notify test_ble_frames
$(addprefix $(BUILD)/,$(BLE_SUITES)): $(BUILD)/%: $(OC_GEN)/bmu_kconfig.h
	$(CXX) $(CXXFLAGS) $(SAN) -Wno-missing-field-initializers -Wno-unused-parameter $(BLE_DEFS) \
		$(UNITY_INC) -Istubs_io $(BASE_INC) -I../components/bmu_ble/include \
		-I../components/bmu_display/include -DTEST_OUT_DIR='"$(BUILD)"' \
		-o $@ $*/main/$*.cpp $(BLE_PROD) $(UNITY_SRC)

# Rewrites the versioned BLE reference frames after a deliberate change.
frames: $(BUILD)/test_ble_frames
	FRAMES_WRITE=1 ./$(BUILD)/test_ble_frames

# The advertised state of charge depends on the chemistry profile.
VIC_LIFEPO4 = $(BUILD)/test_ble_victron_lifepo4
$(VIC_LIFEPO4): test_ble_victron/main/test_ble_victron.cpp $(ALL_DEPS) $(OC_GEN)/bmu_kconfig.h | unity
	$(CXX) $(CXXFLAGS) $(SAN) -Wno-missing-field-initializers -Wno-unused-parameter $(UNITY_INC) \
		-DBMU_TEST_CHOIX_FORCE -DCONFIG_BMU_CHEMISTRY_LIFEPO4_8S=1 -Istubs_io $(BASE_INC) -o $@ $< $(UNITY_SRC)

# The bit-bang driver is C: compiled as C, then linked with the test.
BB_DEFS = -DCONFIG_BMU_I2C_BB_ENABLED=1
$(BUILD)/test_i2c_bitbang: $(OC_GEN)/bmu_kconfig.h
	$(CC) -Wall -Wextra -std=gnu11 $(SAN) $(BB_DEFS) -Istubs_io $(BASE_INC) -c -o $(BUILD)/bmu_i2c_bitbang.o \
		../components/bmu_i2c_bitbang/bmu_i2c_bitbang.c
	$(CXX) $(CXXFLAGS) $(SAN) $(BB_DEFS) $(UNITY_INC) -Istubs_io $(BASE_INC) -o $@ \
		test_i2c_bitbang/main/test_i2c_bitbang.cpp $(BUILD)/bmu_i2c_bitbang.o $(UNITY_SRC)

# ── Run ──────────────────────────────────────────────────────────
# Fails if a suite fails, runs no case, or if no suite ran at all.
run: check_suites $(RUN_BINS)
	@ran=0; failed=""; \
	for t in $(RUN_BINS); do \
		echo "--- $$t ---"; \
		ASAN_OPTIONS=detect_leaks=0 ./$$t > $$t.log 2>&1; rc=$$?; \
		cat $$t.log; \
		ran=$$((ran+1)); \
		if [ $$rc -ne 0 ] || ! grep -Eq '^[1-9][0-9]* Tests 0 Failures' $$t.log; then failed="$$failed $$t"; fi; \
	done; \
	if [ $$ran -eq 0 ]; then echo "NO SUITE RAN"; exit 1; fi; \
	if [ -n "$$failed" ]; then echo "FAILED SUITES:$$failed"; exit 1; fi; \
	echo "=== $$ran suite runs passed ==="

clean:
	rm -rf $(BUILD)
	rm -rf $(UNITY_DIR)
