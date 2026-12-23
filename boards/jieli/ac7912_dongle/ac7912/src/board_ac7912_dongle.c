#include "app_config.h"

#include "asm/gpio.h"
#include "asm/includes.h"
#include "asm/sfc_norflash_api.h"
#include "device/includes.h"
#include "generic/printf.h"
#include "server/audio_dev.h"
#include "syscfg/syscfg_id.h"
#include "system/includes.h"
#include "wifi/wifi_connect.h"

#include "h2_jieli_wl82_platform_core.h"
#include "h2_pal_unsupported.h"
#include "otg_ac7912_dongle_board.h"
#include "otg_ac7912_dongle_pins.h"

#include <string.h>

/* Default WL82 24 MHz RF calibration matching the reference 2.4 GHz network. */
const struct wifi_calibration_param wifi_calibration_param = {
    .xosc_l = 0x0b,
    .xosc_r = 0x0b,
    .pa_trim_data = {1, 7, 4, 7, 11, 1, 7},
    .mcs_dgain =
        {
            45, 45, 45, 42, 60, 60, 75, 70, 62, 52,
            50, 38, 62, 80, 70, 62, 50, 48, 40, 36,
        },
};

void wifi_get_xosc(u8* xosc) {
  if (xosc == NULL) return;
  xosc[0] = wifi_calibration_param.xosc_l;
  xosc[1] = wifi_calibration_param.xosc_r;
}

int wifi_get_pa_trim_data(u8* pa_data) {
  if (pa_data == NULL) return 0;
  memcpy(pa_data, wifi_calibration_param.pa_trim_data,
         sizeof(wifi_calibration_param.pa_trim_data));
  return 1;
}

const struct irq_info irq_info_table[] = {
#ifdef CONFIG_IPMASK_ENABLE
    {IRQ_SOFT5_IDX, 6, 0},
    {IRQ_SOFT4_IDX, 6, 1},
#endif
#if CPU_CORE_NUM == 1
    {IRQ_SOFT5_IDX, 7, 0},
    {IRQ_SOFT4_IDX, 7, 1},
    {-2, -2, -2},
#endif
    {-1, -1, -1},
};

/* Debug console TX-only on PB3 (CON4 pin 2), matching U-Boot UTTX=PB03. */
UART2_PLATFORM_DATA_BEGIN(uart2_data)
    .baudrate = OTG_AC7912_DONGLE_DEBUG_UART_BAUD,
    .port = PORT_REMAP,
    .output_channel = OUTPUT_CHANNEL0,
    .tx_pin = OTG_AC7912_DONGLE_DEBUG_UART_TX_PIN,
    .rx_pin = -1,
    .max_continue_recv_cnt = 256,
    .idle_sys_clk_cnt = 500000,
    .clk_src = PLL_48M,
    .flags = UART_DEBUG,
UART2_PLATFORM_DATA_END();

/* On-board analog MEMS microphone (MIC3 on PH9/PH8). No speaker DAC output. */
static const struct dac_platform_data dac_data = {
    .sw_differ = 0,
    .pa_auto_mute = 0,
    .pa_mute_port = 0xff,
    .pa_mute_value = 0,
    .differ_output = 0,
    .hw_channel = 0x05,
    .ch_num = 2,
    .vcm_init_delay_ms = 200,
    .mute_delay_ms = 50,
};

static const struct adc_platform_data adc_data = {
    .mic_channel = OTG_AC7912_DONGLE_MIC_ADC_CHANNEL,
    .mic_ch_num = OTG_AC7912_DONGLE_MIC_ADC_NUM,
    .isel = 2,
    .dump_num = 480,
};

static const struct audio_pf_data audio_pf_data = {
    .adc_pf_data = &adc_data,
    .dac_pf_data = &dac_data,
};

static const struct audio_platform_data audio_data = {
    .private_data = (void*)&audio_pf_data,
};

static const struct low_power_param power_param = {
    .config = TCFG_LOWPOWER_LOWPOWER_SEL,
    .btosc_disable = TCFG_LOWPOWER_BTOSC_DISABLE,
    .vddiom_lev = TCFG_LOWPOWER_VDDIOM_LEVEL,
    .vddiow_lev = TCFG_LOWPOWER_VDDIOW_LEVEL,
    .vdc14_dcdc = TRUE,
    .vdc14_lev = VDC14_VOL_SEL_LEVEL,
    .sysvdd_lev = SYSVDD_VOL_SEL_LEVEL,
    .vlvd_enable = TRUE,
    .vlvd_value = VLVD_SEL_25V,
};

/* K2 on PB1 serves as both user button and Bluetooth/RF wakeup input. */
static const struct port_wakeup dongle_rf_wakeup_port = {
    .edge = FALLING_EDGE,
    .attribute = BLUETOOTH_RESUME,
    .iomap = OTG_AC7912_DONGLE_BUTTON_PIN,
    .low_power = POWER_SLEEP_WAKEUP | POWER_OFF_WAKEUP,
};

static const struct long_press dongle_rf_long_press = {
    .enable = FALSE,
    .use_sec4 = TRUE,
    .edge = FALLING_EDGE,
    .iomap = OTG_AC7912_DONGLE_BUTTON_PIN,
};

static const struct sub_wakeup dongle_rf_sub_wakeup = {
    .attribute = BLUETOOTH_RESUME,
};

static const struct charge_wakeup dongle_rf_charge_wakeup = {
    .attribute = BLUETOOTH_RESUME,
};

static const struct wakeup_param dongle_rf_wakeup_param = {
    .port[OTG_AC7912_DONGLE_BUTTON_PIN / IO_GROUP_NUM] = &dongle_rf_wakeup_port,
    .sub = &dongle_rf_sub_wakeup,
    .charge = &dongle_rf_charge_wakeup,
    .lpres = &dongle_rf_long_press,
};

REGISTER_DEVICES(device_table) = {
    {"uart2", &uart_dev_ops, (void*)&uart2_data},
    {"audio", &audio_dev_ops, (void*)&audio_data},
    {"rtc", &rtc_dev_ops, NULL},
};

#ifdef CONFIG_DEBUG_ENABLE
void debug_uart_init(void) { uart_init(&uart2_data); }
#endif

static void dongle_gpio_init(void) {
  /* LED2 on PC10: active-HIGH output, off initially. */
  gpio_set_die(OTG_AC7912_DONGLE_LED_PIN, 1);
  gpio_set_pull_up(OTG_AC7912_DONGLE_LED_PIN, 0);
  gpio_set_pull_down(OTG_AC7912_DONGLE_LED_PIN, 0);
  gpio_direction_output(OTG_AC7912_DONGLE_LED_PIN, 0);

  /* K2 on PB1: active-LOW input with internal pull-up. */
  gpio_set_die(OTG_AC7912_DONGLE_BUTTON_PIN, 1);
  gpio_set_pull_up(OTG_AC7912_DONGLE_BUTTON_PIN, 1);
  gpio_set_pull_down(OTG_AC7912_DONGLE_BUTTON_PIN, 0);
  gpio_direction_input(OTG_AC7912_DONGLE_BUTTON_PIN);
}

void board_early_init(void) {
  devices_init();
  dongle_gpio_init();
}

void board_init(void) {
  power_init(&power_param);
  power_keep_state(POWER_KEEP_RESET);
  power_wakeup_init(&dongle_rf_wakeup_param);
  adc_init();
  extern void cfg_file_parse(void);
  cfg_file_parse();
}

void app_default_event_handler(struct sys_event* event) { (void)event; }

void otg_ac7912_dongle_set_led(bool on) {
  int level = on ? 1 : 0;
#if !OTG_AC7912_DONGLE_LED_ACTIVE_HIGH
  level = !level;
#endif
  gpio_direction_output(OTG_AC7912_DONGLE_LED_PIN, level);
}

bool otg_ac7912_dongle_button_pressed(void) {
  int level = gpio_read(OTG_AC7912_DONGLE_BUTTON_PIN);
#if OTG_AC7912_DONGLE_BUTTON_ACTIVE_LOW
  return level == 0;
#else
  return level != 0;
#endif
}

int otg_ac7912_dongle_get_base_mac(uint8_t out_mac[6]) {
  if (out_mac == NULL) return H2_PAL_ERR_INVALID_ARG;

  static const uint8_t kErased[6] = {0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu};
  static const uint8_t kZero[6] = {0u, 0u, 0u, 0u, 0u, 0u};

  if (syscfg_read(CFG_BT_MAC_ADDR, out_mac, 6u) == 6 &&
      memcmp(out_mac, kErased, 6u) != 0 && memcmp(out_mac, kZero, 6u) != 0) {
    out_mac[0] = (uint8_t)((out_mac[0] & 0xfeu) | 0x02u);
    return H2_PAL_OK;
  }

  /* Derive a stable locally administered unicast MAC from the NOR flash UID. */
  uint8_t flash_uid[16];
  memset(flash_uid, 0, sizeof(flash_uid));
  const u8* uid = get_norflash_uuid();
  if (uid != NULL) {
    memcpy(flash_uid, uid, sizeof(flash_uid));
  }
  uint32_t crc32 = CRC32(flash_uid, sizeof(flash_uid));
  uint16_t crc16 = CRC16(flash_uid, sizeof(flash_uid));
  out_mac[0] = (uint8_t)(((crc32 & 0xffu) & 0xfeu) | 0x02u);
  out_mac[1] = (uint8_t)((crc32 >> 8) & 0xffu);
  out_mac[2] = (uint8_t)((crc32 >> 16) & 0xffu);
  out_mac[3] = (uint8_t)((crc32 >> 24) & 0xffu);
  out_mac[4] = (uint8_t)(crc16 & 0xffu);
  out_mac[5] = (uint8_t)((crc16 >> 8) & 0xffu);
  if (memcmp(out_mac + 1, kZero, 5u) == 0) {
    out_mac[5] = 0x12u;
  }
  return H2_PAL_OK;
}

void otg_ac7912_dongle_format_serial(char* out, size_t capacity) {
  if (out == NULL || capacity == 0u) return;
  uint8_t mac[6];
  if (otg_ac7912_dongle_get_base_mac(mac) != H2_PAL_OK) {
    memset(mac, 0, sizeof(mac));
    mac[0] = 0x02u;
    mac[5] = 0x12u;
  }
  (void)snprintf(out, capacity, "%02X%02X%02X%02X%02X%02X", mac[0], mac[1],
                 mac[2], mac[3], mac[4], mac[5]);
}

h2_pal_result_t otg_ac7912_dongle_runtime_config(
    h2_runtime_config_t* out_config) {
  if (out_config == NULL) return H2_PAL_ERR_INVALID_ARG;
  *out_config = (h2_runtime_config_t){
      .board = "ac7912_dongle",
      .target = "wl82",
      .chip = "ac7912ab",
      .firmware_info = h2_jieli_wl82_platform_firmware_info_api(),
      .device_identity = h2_jieli_wl82_platform_device_identity_api(),
      .image = h2_pal_unsupported_image_api(),
      .io_stream = h2_pal_unsupported_io_stream_api(),
      .mem = h2_jieli_wl82_platform_mem_api(),
      .log = h2_jieli_wl82_platform_log_api(),
      .time = h2_jieli_wl82_platform_time_api(),
      .timer = h2_jieli_wl82_platform_timer_api(),
      .task = h2_jieli_wl82_platform_task_api(),
      .queue = h2_jieli_wl82_platform_queue_api(),
      .sync = h2_jieli_wl82_platform_sync_api(),
      .fs = h2_pal_unsupported_fs_api(),
      .disk = h2_pal_unsupported_disk_api(),
      .pref = h2_pal_unsupported_pref_api(),
      .crypto = h2_pal_unsupported_crypto_api(),
      .http = h2_pal_unsupported_http_api(),
      .net = h2_pal_unsupported_net_api(),
      .netif = h2_pal_unsupported_netif_api(),
      .mqtt = h2_pal_unsupported_mqtt_api(),
      .webrtc = h2_pal_unsupported_webrtc_api(),
      .wifi_sta = h2_pal_unsupported_wifi_sta_api(),
      .wifi_ap = h2_pal_unsupported_wifi_ap_api(),
      .wifi_csi = h2_pal_unsupported_wifi_csi_api(),
      .wifi_settings = h2_pal_unsupported_wifi_settings_api(),
      .ble_host = h2_pal_unsupported_ble_host_api(),
      .modem = h2_pal_unsupported_modem_api(),
      .power = h2_pal_unsupported_power_api(),
      .display = h2_pal_unsupported_display_api(),
      .audio = h2_pal_unsupported_audio_api(),
      .audio_decoder = h2_pal_unsupported_audio_decoder_api(),
      .periph = h2_pal_unsupported_periph_api(),
      .button = h2_pal_unsupported_button_api(),
      .touch = h2_pal_unsupported_touch_api(),
      .buzzer = h2_pal_unsupported_buzzer_api(),
      .nfc = h2_pal_unsupported_nfc_api(),
      .nfc_card_emulation = h2_pal_unsupported_nfc_card_emulation_api(),
      .imu = h2_pal_unsupported_imu_api(),
      .gpio_irq = h2_pal_unsupported_gpio_irq_api(),
      .led = h2_pal_unsupported_led_api(),
      .switch_api = h2_pal_unsupported_switch_api(),
      .pwm_switch = h2_pal_unsupported_pwm_switch_api(),
      .input = h2_pal_unsupported_input_api(),
      .system_event = h2_jieli_wl82_platform_system_event_api(),
      .video_decoder = h2_pal_unsupported_video_decoder_api(),
  };
  return H2_PAL_OK;
}
