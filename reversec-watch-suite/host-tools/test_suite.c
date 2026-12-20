#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../main/pcap_buf.h"
#include "../main/nrf_sniffer.h"
#include "../main/rf_detectors.h"

static void test_pcap_buffer(void) {
    uint8_t mem[128];
    pcap_buf_t pb;
    assert(pcap_buf_init(&pb, mem, sizeof(mem), PCAP_DLT_IEEE802_11));
    assert(pcap_buf_total_bytes(&pb) == 24);
    assert(mem[0] == 0xD4 && mem[1] == 0xC3 && mem[2] == 0xB2 && mem[3] == 0xA1);
    assert(mem[20] == 105 && mem[21] == 0);

    uint8_t pkt[20];
    memset(pkt, 0x80, sizeof(pkt));
    assert(pcap_buf_append(&pb, 1000500ULL, pkt, sizeof(pkt), sizeof(pkt)));
    assert(pb.packet_count == 1);
    assert(pcap_buf_total_bytes(&pb) == 24 + 16 + 20);

    /* Second packet fits (24 + 36 + 36 = 96 <= 128), third overflows */
    assert(pcap_buf_append(&pb, 2000000ULL, pkt, sizeof(pkt), sizeof(pkt)));
    assert(!pcap_buf_append(&pb, 3000000ULL, pkt, sizeof(pkt), sizeof(pkt)));
    assert(pb.dropped_count == 1);

    pcap_buf_reset(&pb, PCAP_DLT_NORDIC_BLE);
    assert(pb.packet_count == 0 && pb.dropped_count == 0);
    assert(pcap_buf_total_bytes(&pb) == 24);
    assert(mem[20] == (PCAP_DLT_NORDIC_BLE & 0xFF) && mem[21] == (PCAP_DLT_NORDIC_BLE >> 8));
    printf("PASS: test_pcap_buffer\n");
}

static void test_nrf_sniffer_parser(void) {
    uint8_t mem[512];
    pcap_buf_t pb;
    assert(pcap_buf_init(&pb, mem, sizeof(mem), PCAP_DLT_NORDIC_BLE));

    nrf_sniffer_state_t sn;
    nrf_sniffer_init(&sn);

    /* Build a SLIP-framed Nordic nRF Sniffer v3 BLE event packet on ch 37, RSSI -55 dBm, CRC OK */
    uint8_t slip_pkt[] = {
        0xAB,                               /* SLIP_START */
        0x11, 0x00,                         /* payload_len = 17 (incl. 1B pad) */
        0x03,                               /* proto_ver = 3 */
        0x01, 0x00,                         /* counter = 1 */
        0x06,                               /* pkt_id = EVENT_V3 */
        0x0A,                               /* ble_hdr_len = 10 */
        0x01,                               /* flags = CRC_OK */
        37,                                 /* channel = 37 (adv) */
        55,                                 /* rssi mag = 55 -> -55 dBm */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* event_counter + delta */
        0x00,                               /* 1-byte v3 DMA alignment pad (stripped on export) */
        0xCD, 0xAC,                         /* escaped 0xAB = first byte of BLE Access Address */
        0xBC                                /* SLIP_END */
    };

    int n = nrf_sniffer_feed(&sn, slip_pkt, sizeof(slip_pkt), 123456ULL, &pb);
    assert(n == 1);
    assert(sn.ble_packets == 1);
    assert(sn.adv_packets == 1);
    assert(sn.data_packets == 0);
    assert(sn.crc_ok_packets == 1);
    assert(sn.last_channel == 37);
    assert(sn.last_rssi == -55);
    assert(pb.packet_count == 1);
    /* Verify alignment byte was stripped and Access Address starts cleanly at offset 17 in DLT pkt */
    assert(mem[24 + 16 + 17] == 0xAB);

    uint8_t cmd[16];
    size_t clen = nrf_sniffer_build_scan_cmd(cmd, sizeof(cmd));
    assert(clen == 9 && cmd[0] == 0xAB && cmd[3] == 0x01 && cmd[6] == 0x07 && cmd[7] == 0x00 && cmd[8] == 0xBC);
    printf("PASS: test_nrf_sniffer_parser\n");
}

static void test_ble_healthcare_audit(void) {
    rf_detector_state_t st;
    rf_detectors_init(&st);

    /* Simulated CGM (0x181F) device with public MAC, connectable ADV_IND, cleartext name & service data */
    const uint8_t mac[6] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    const uint8_t adv[] = {
        0x03, 0x03, 0x1F, 0x18,                         /* Complete 16-bit UUID: 0x181F (CGM) */
        0x09, 0x09, 'D','e','x','C','G','M','-','1',    /* Complete Local Name */
        0x05, 0x16, 0x1F, 0x18, 0x6E, 0x00              /* Service Data 0x16 on 0x181F (cleartext reading) */
    };
    rf_detectors_on_ble_adv_ex(&st, mac, 0 /* public */, 0 /* ADV_IND */, -62, adv, sizeof(adv), 10);

    assert(st.health_dev_count == 1);
    assert(st.health_devs[0].kind == BLE_HEALTH_CGM);
    assert(st.health_devs[0].uuid16 == 0x181F);
    assert(strcmp(st.health_devs[0].name, "DexCGM-1") == 0);
    assert((st.health_devs[0].audit_flags & BLE_AUDIT_STATIC_ADDR) != 0);
    assert((st.health_devs[0].audit_flags & BLE_AUDIT_CONNECTABLE) != 0);
    assert((st.health_devs[0].audit_flags & BLE_AUDIT_CLEARTEXT_NAME) != 0);
    assert((st.health_devs[0].audit_flags & BLE_AUDIT_CLEARTEXT_DATA) != 0);
    assert(st.alert_count >= 1 && st.alerts[0].kind == RF_ALERT_BLE_HEALTH);
    printf("PASS: test_ble_healthcare_audit\n");
}

int main(void) {
    test_pcap_buffer();
    test_nrf_sniffer_parser();
    test_ble_healthcare_audit();
    printf("ALL SUITE TESTS PASSED\n");
    return 0;
}
