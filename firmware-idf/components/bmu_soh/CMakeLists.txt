# Les dépendances sont résolues avant la lecture du sdkconfig : elles doivent
# être identiques dans les deux branches.
set(SOH_REQUIRES bmu_protection bmu_ina237)
set(SOH_PRIV_REQUIRES bmu_config bmu_rint espressif__esp-tflite-micro esp_timer)

if(CONFIG_BMU_SOH_ENABLED)
    idf_component_register(
        SRCS "bmu_soh.cpp"
        INCLUDE_DIRS "include"
        REQUIRES ${SOH_REQUIRES}
        PRIV_REQUIRES ${SOH_PRIV_REQUIRES}
        EMBED_FILES "models/fpnn_soh_int8.tflite"
    )
else()
    idf_component_register(
        SRCS "bmu_soh_stub.c"
        INCLUDE_DIRS "include"
        REQUIRES ${SOH_REQUIRES}
        PRIV_REQUIRES ${SOH_PRIV_REQUIRES}
    )
endif()
