cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(kxkm-bmu)

# NimBLE ne mène par défaut qu'une procédure de sécurité à la fois : un inconnu
# qui en tient une prive les appareils liés de chiffrement. Une par connexion,
# pour tous les composants (le composant bt compris).
if(NOT CONFIG_BT_NIMBLE_MAX_CONNECTIONS)
    message(FATAL_ERROR "CONFIG_BT_NIMBLE_MAX_CONNECTIONS indisponible")
endif()
idf_build_set_property(COMPILE_DEFINITIONS
    "MYNEWT_VAL_BLE_SM_MAX_PROCS=${CONFIG_BT_NIMBLE_MAX_CONNECTIONS}" APPEND)
