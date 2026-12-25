#!/usr/bin/env bash
# Fails unless the generated sdkconfig has the expected safety settings.
# Usage: check_sdkconfig.sh <sdkconfig> <liion_7s|lifepo4_8s>
set -u

[ $# -eq 2 ] && [ -r "$1" ] || { echo "usage: $0 <sdkconfig> <liion_7s|lifepo4_8s>"; exit 2; }
file=$1

case $2 in
    liion_7s)   chem=CONFIG_BMU_CHEMISTRY_LIION_7S;   max=29400; ret=25200; ovret=28900 ;;
    lifepo4_8s) chem=CONFIG_BMU_CHEMISTRY_LIFEPO4_8S; max=29200; ret=25600; ovret=28000 ;;
    *) echo "unknown profile: $2"; exit 2 ;;
esac

failed=0
expect() {
    grep -qxF -- "$1" "$file" || { echo "missing in $file: $1"; failed=1; }
}

# A hang must reboot: the blind all-off at boot reopens the channels
expect "CONFIG_ESP_TASK_WDT_INIT=y"
expect "CONFIG_ESP_TASK_WDT_PANIC=y"
expect "CONFIG_ESP_TASK_WDT_TIMEOUT_S=15"
expect "CONFIG_FREERTOS_HZ=1000"
# Pairing: no legacy, Secure Connections, bonds persisted
expect "# CONFIG_BT_NIMBLE_SM_LEGACY is not set"
expect "CONFIG_BT_NIMBLE_SM_SC=y"
expect "CONFIG_BT_NIMBLE_NVS_PERSIST=y"
# A faulty PSRAM must not abort before app_main
expect "CONFIG_SPIRAM_IGNORE_NOTFOUND=y"
expect "# CONFIG_SPIRAM_MEMTEST is not set"
# Protection thresholds of the profile
expect "$chem=y"
expect "CONFIG_BMU_MIN_VOLTAGE_MV=24000"
expect "CONFIG_BMU_MAX_VOLTAGE_MV=$max"
expect "CONFIG_BMU_RETURN_VOLTAGE_MV=$ret"
expect "CONFIG_BMU_OV_RETURN_VOLTAGE_MV=$ovret"
expect "CONFIG_BMU_MAX_CURRENT_MA=10000"
expect "CONFIG_BMU_OVERCURRENT_FACTOR=1400"
expect "CONFIG_BMU_VOLTAGE_DIFF_MV=500"
expect "CONFIG_BMU_IMBALANCE_CUT_MV=1000"

[ $failed -eq 0 ] && echo "sdkconfig OK ($2)"
exit $failed
