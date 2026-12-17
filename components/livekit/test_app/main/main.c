/*
 * Copyright 2026 LiveKit, Inc.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "codec_board.h"
#include "codec_init.h"
#include "helpers.h"
#include "media.h"
#include "unity_test_utils_memory.h"
#include "unity.h"

#include "livekit_internal.h"

// MARK: - Main

void app_main(void) {
    livekit_system_init();

    #if CONFIG_IDF_TARGET_ESP32P4
    set_codec_board_type("ESP32_P4_DEV_V14");
    #else
    set_codec_board_type("ESP32_S3_BOX_3");
    #endif
    codec_init_cfg_t cfg = { .reuse_dev = false };
    init_codec(&cfg);
    media_init();

    printf("LiveKit Test Application\n");
    UNITY_BEGIN();
    unity_run_menu();
    UNITY_END();
}

// MARK: - Setup and teardown

#define TEST_MEMORY_LEAK_THRESHOLD 512 // bytes

void setUp() {
    unity_utils_set_leak_level(TEST_MEMORY_LEAK_THRESHOLD);
    unity_utils_record_free_mem();
}

void tearDown() {
    unity_utils_evaluate_leaks();
}

// MARK: - Test cases

TEST_CASE("initialize", "[basic]")
{
    livekit_room_options_t room_options = {
        .publish = {
            .kind = LIVEKIT_MEDIA_TYPE_AUDIO,
            .audio_encode = {
                .codec = LIVEKIT_AUDIO_CODEC_OPUS,
                .sample_rate = 16000,
                .channel_count = 1
            },
            .capturer = media_get_capturer()
        },
        .subscribe = {
            .kind = LIVEKIT_MEDIA_TYPE_AUDIO,
            .renderer = media_get_renderer()
        }
    };

    livekit_room_handle_t room_handle;
    livekit_err_t res = livekit_room_create(&room_handle, &room_options);
    TEST_ASSERT_NOT_NULL_MESSAGE(room_handle, "Room handle is NULL after creation");
    TEST_ASSERT_EQUAL_MESSAGE(LIVEKIT_ERR_NONE, res, "Failed to create room");

    livekit_connection_state_t state = livekit_room_get_state(room_handle);
    TEST_ASSERT_EQUAL(LIVEKIT_CONNECTION_STATE_DISCONNECTED, state);

    res = livekit_room_destroy(room_handle);
    TEST_ASSERT_EQUAL_MESSAGE(LIVEKIT_ERR_NONE, res, "Failed to destroy room");
}

static const struct {
    const char *name;
    livekit_pb_candidate_protocol_t value;
} candidate_protocols[] = {
    { "udp", LIVEKIT_PB_CANDIDATE_PROTOCOL_UDP },
    { "tcp", LIVEKIT_PB_CANDIDATE_PROTOCOL_TCP },
    { "tls", LIVEKIT_PB_CANDIDATE_PROTOCOL_TLS },
};

TEST_CASE("candidate protocol in signaling URL", "[basic]")
{
    url_build_options options = { .server_url = "wss://example.org" };
    char *url = NULL;
    TEST_ASSERT_TRUE(url_build(&options, &url));
    TEST_ASSERT_NULL(strstr(url, "&candidate_protocol="));
    free(url);

    options.has_candidate_protocol = true;
    for (size_t i = 0; i < sizeof(candidate_protocols) / sizeof(candidate_protocols[0]); i++) {
        options.candidate_protocol = candidate_protocols[i].value;
        TEST_ASSERT_TRUE(url_build(&options, &url));
        const char *param = strstr(url, "&candidate_protocol=");
        TEST_ASSERT_NOT_NULL(param);
        TEST_ASSERT_EQUAL_STRING(candidate_protocols[i].name, param + strlen("&candidate_protocol="));
        free(url);
    }

    options.candidate_protocol = (livekit_pb_candidate_protocol_t)99;
    TEST_ASSERT_FALSE(url_build(&options, &url));
}

// MARK: - E2E test cases

TEST_CASE("connect", "[e2e]")
{
    // Read first so the prompts don't interleave with network logs
    char ssid[33], password[65], url[128], token[1024], protocol[16];
    read_param("WIFI_SSID", ssid, sizeof(ssid));
    read_param("WIFI_PASSWORD", password, sizeof(password));
    read_param("LIVEKIT_URL", url, sizeof(url));
    read_param("TOKEN", token, sizeof(token));
    read_param("CANDIDATE_PROTOCOL", protocol, sizeof(protocol));

    url_build_options connect_options = { .server_url = url };
    if (strcmp(protocol, "default") != 0) {
        for (size_t i = 0; i < sizeof(candidate_protocols) / sizeof(candidate_protocols[0]); i++) {
            if (strcmp(protocol, candidate_protocols[i].name) == 0) {
                connect_options.has_candidate_protocol = true;
                connect_options.candidate_protocol = candidate_protocols[i].value;
                break;
            }
        }
        TEST_ASSERT_TRUE_MESSAGE(connect_options.has_candidate_protocol, "Unknown candidate protocol");
    }

    network_connect(ssid, password);
    unity_utils_record_free_mem(); // Exclude the network from the leak check

    // Coarse: lwIP may still hold the closed TCP connection (~2 KB) and libraries
    // keep lazily initialized state, so this only catches gross leaks
    unity_utils_set_leak_level(8192);

    livekit_room_options_t options = {
        .publish = {
            .kind = LIVEKIT_MEDIA_TYPE_AUDIO,
            .audio_encode = {
                .codec = LIVEKIT_AUDIO_CODEC_OPUS,
                .sample_rate = 16000,
                .channel_count = 1
            },
            .capturer = media_get_capturer()
        },
        .subscribe = {
            .kind = LIVEKIT_MEDIA_TYPE_AUDIO,
            .renderer = media_get_renderer()
        }
    };
    livekit_room_handle_t room_handle;
    livekit_err_t res = livekit_room_create(&room_handle, &options);
    TEST_ASSERT_EQUAL_MESSAGE(LIVEKIT_ERR_NONE, res, "Failed to create room");

    if (connect_options.has_candidate_protocol) {
        res = livekit_room_connect_with_options(room_handle, &connect_options, token);
    } else {
        res = livekit_room_connect(room_handle, url, token);
    }
    TEST_ASSERT_EQUAL_MESSAGE(LIVEKIT_ERR_NONE, res, "Failed to start connection");

    for (int i = 0; i < 300 && livekit_room_get_state(room_handle) != LIVEKIT_CONNECTION_STATE_CONNECTED; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    livekit_connection_state_t state = livekit_room_get_state(room_handle);
    TEST_ASSERT_EQUAL_MESSAGE(LIVEKIT_CONNECTION_STATE_CONNECTED, state, "Room did not connect within 30s");

    // Close is asynchronous
    TEST_ASSERT_EQUAL(LIVEKIT_ERR_NONE, livekit_room_close(room_handle));
    for (int i = 0; i < 50 && livekit_room_get_state(room_handle) != LIVEKIT_CONNECTION_STATE_DISCONNECTED; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    state = livekit_room_get_state(room_handle);
    TEST_ASSERT_EQUAL_MESSAGE(LIVEKIT_CONNECTION_STATE_DISCONNECTED, state, "Room did not disconnect within 5s");
    TEST_ASSERT_EQUAL(LIVEKIT_ERR_NONE, livekit_room_destroy(room_handle));
}
