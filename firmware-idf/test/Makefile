# Host-compiled Unity tests for ESP-IDF firmware
# Usage: make all

CXX      ?= g++
CXXFLAGS  = -Wall -Wextra -DNATIVE_TEST -std=c++17
UNITY_DIR = unity
UNITY_SRC = $(UNITY_DIR)/unity.c
UNITY_INC = -I$(UNITY_DIR)
BUILD     = build

# Includes composants partagés (bmu_types.h nécessaire pour certaines suites)
COMP_INC  = -I../components/bmu_types/include

TESTS = test_protection test_ble_victron test_config_labels test_vedirect_parser test_i2c_bitbang \
        test_ble_soh test_health_score test_rint test_snapshot test_victron_gatt test_victron_scan \
        test_overcurrent test_security test_soh_features
BINS  = $(addprefix $(BUILD)/,$(TESTS))

.PHONY: all clean download_unity run lifepo4

all: download_unity $(BINS) run

download_unity:
	@if [ ! -f $(UNITY_DIR)/unity.h ]; then \
		echo "Downloading Unity..."; \
		mkdir -p $(UNITY_DIR); \
		curl -sL https://raw.githubusercontent.com/ThrowTheSwitch/Unity/v2.6.1/src/unity.h -o $(UNITY_DIR)/unity.h; \
		curl -sL https://raw.githubusercontent.com/ThrowTheSwitch/Unity/v2.6.1/src/unity.c -o $(UNITY_DIR)/unity.c; \
		curl -sL https://raw.githubusercontent.com/ThrowTheSwitch/Unity/v2.6.1/src/unity_internals.h -o $(UNITY_DIR)/unity_internals.h; \
	fi

# Règle générique : toutes les suites sauf test_ble_soh
$(BUILD)/%: %/main/*.cpp download_unity
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(UNITY_INC) $(COMP_INC) -o $@ $< $(UNITY_SRC)

# test_ble_soh : entry point app_main() (style ESP-IDF), setUp/tearDown absents
# On génère un wrapper qui fournit setUp(), tearDown() et main()
$(BUILD)/test_ble_soh: test_ble_soh/main/test_ble_soh.cpp download_unity
	@mkdir -p $(BUILD)
	@printf 'extern "C" void app_main(void);\nextern "C" void setUp(void) {}\nextern "C" void tearDown(void) {}\nint main(void) { app_main(); return 0; }\n' > $(BUILD)/test_ble_soh_main.cpp
	$(CXX) $(CXXFLAGS) $(UNITY_INC) -o $@ test_ble_soh/main/test_ble_soh.cpp $(BUILD)/test_ble_soh_main.cpp $(UNITY_SRC)

# test_security : compile les règles de production BLE et écran (en-têtes purs)
$(BUILD)/test_security: test_security/main/test_security.cpp ../components/bmu_ble/include/bmu_ble_logic.h \
		../components/bmu_display/include/bmu_ui_logic.h ../components/bmu_types/include/bmu_types.h download_unity
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(UNITY_INC) $(COMP_INC) -I../components/bmu_ble/include \
		-I../components/bmu_display/include -o $@ $< $(UNITY_SRC)

# test_soh_features : entrées du modèle SOH de production contre la référence
# produite par scripts/ml (test_soh_features/gen_soh_reference.py).
$(BUILD)/test_soh_features: test_soh_features/main/test_soh_features.cpp test_soh_features/main/soh_reference.h \
		../components/bmu_soh/include/bmu_soh_window.h download_unity
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(EXTRA_CXXFLAGS) $(UNITY_INC) -I../components/bmu_soh/include -o $@ $< $(UNITY_SRC)

# test_overcurrent : compile les vrais composants INA237 + protection sur hôte.
# Les CONFIG_BMU_* viennent des défauts du Kconfig réel de bmu_config.
# EXTRA_CXXFLAGS=-DTEST_MAX_CURRENT_A=10.0f rejoue l'ancienne échelle.
OC_GEN = $(BUILD)/overcurrent
OC_INC = -Itest_overcurrent/stubs -I$(OC_GEN) \
         $(foreach c,types config ina237 protection tca9535 rint soh i2c i2c_bitbang i2c_hotplug climate display,-I../components/bmu_$(c)/include)
OC_SRC = test_overcurrent/main/test_overcurrent.cpp \
         ../components/bmu_i2c/bmu_i2c.cpp \
         ../components/bmu_climate/bmu_climate.cpp \
         ../components/bmu_rint/bmu_rint.cpp \
         ../components/bmu_ina237/bmu_ina237.cpp \
         ../components/bmu_tca9535/bmu_tca9535.cpp \
         ../components/bmu_protection/bmu_battery_manager.cpp \
         ../components/bmu_i2c_hotplug/bmu_i2c_hotplug.cpp \
         ../components/bmu_protection/bmu_protection_store.cpp \
         ../components/bmu_protection/bmu_protection.cpp

$(OC_GEN)/bmu_kconfig.h: ../components/bmu_config/Kconfig ../components/bmu_rint/Kconfig
	@mkdir -p $(OC_GEN)
	awk '$$1=="choice" {c=1} $$1=="endchoice" {c=0} $$1=="config" {n=$$2} \
	     $$1=="default" && c && $$2 ~ /^[A-Z]/ {print "#ifndef BMU_TEST_CHOIX_FORCE\n#define CONFIG_" $$2 " 1\n#endif"} \
	     $$1=="default" && n!="" && $$2 ~ /^[0-9]+$$/ { \
	         if ($$3=="if") print "#if defined(CONFIG_" $$4 ")\n#define CONFIG_" n " " $$2 "\n#endif"; \
	         else {print "#define CONFIG_" n " " $$2; n=""} }' $^ > $@

OC_DEPS = $(OC_SRC) $(wildcard test_overcurrent/main/*.inc test_overcurrent/stubs/*.h test_overcurrent/stubs/*/*.h) $(OC_GEN)/bmu_kconfig.h

# Même suite avec l'autre profil de chimie (le défaut est celui du Kconfig).
lifepo4: download_unity $(BUILD)/test_overcurrent_lifepo4
	./$(BUILD)/test_overcurrent_lifepo4

$(BUILD)/test_overcurrent_lifepo4: EXTRA_CXXFLAGS += -DBMU_TEST_CHOIX_FORCE -DCONFIG_BMU_CHEMISTRY_LIFEPO4_8S=1

$(BUILD)/test_overcurrent $(BUILD)/test_overcurrent_lifepo4: $(OC_DEPS) download_unity
	$(CXX) $(CXXFLAGS) $(EXTRA_CXXFLAGS) -DCONFIG_BMU_I2C_BB_ENABLED=1 -DCONFIG_BMU_I2C_HOTPLUG_INTERVAL_S=10 \
		-DCONFIG_BMU_I2C_HOTPLUG_STACK_SIZE=3072 -DCONFIG_BMU_I2C_HOTPLUG_TASK_PRIORITY=3 -Wno-missing-field-initializers $(UNITY_INC) $(OC_INC) -o $@ $(OC_SRC) $(UNITY_SRC)

run: $(BINS)
	@echo "=== Running all host tests ==="
	@failed=0; \
	for t in $(BINS); do \
		echo "--- $$t ---"; \
		./$$t || failed=1; \
	done; \
	if [ $$failed -ne 0 ]; then echo "SOME TESTS FAILED"; exit 1; fi
	@echo "=== All tests passed ==="

clean:
	rm -rf $(BUILD)
	rm -rf $(UNITY_DIR)
