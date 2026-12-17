idf_component_register(SRC_DIRS "."
                       INCLUDE_DIRS "../../include"
                       PRIV_INCLUDE_DIRS "../../core" "../../protocol"
                       PRIV_REQUIRES test_utils unity espcoredump esp_event esp_netif esp_wifi nvs_flash protocol_examples_common nanopb)
