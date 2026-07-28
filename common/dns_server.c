/* Minimal catch-all DNS server, used by wifi_provisioning's captive portal

   Adapted from ESP-IDF's examples/protocols/http_server/captive_portal/components/dns_server
   (SPDX-License-Identifier: Unlicense OR CC0-1.0), trimmed to always answer with a single
   fixed IPv4 address instead of a configurable name/netif rule table.
*/

#include "dns_server.h"
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#define TAG "DNS_SERVER"
#define DNS_PORT 53
#define DNS_MAX_LEN 256
#define OPCODE_MASK 0x7800
#define QR_FLAG (1 << 7)
#define QD_TYPE_A 0x0001
#define ANS_TTL_SEC 60

typedef struct __attribute__((packed)) {
  uint16_t id;
  uint16_t flags;
  uint16_t qd_count;
  uint16_t an_count;
  uint16_t ns_count;
  uint16_t ar_count;
} dns_header_t;

typedef struct {
  uint16_t type;
  uint16_t class;
} dns_question_t;

typedef struct __attribute__((packed)) {
  uint16_t ptr_offset;
  uint16_t type;
  uint16_t class;
  uint32_t ttl;
  uint16_t addr_len;
  uint32_t ip_addr;
} dns_answer_t;

static uint32_t s_answer_ip;  // network byte order; every A query gets this answer

// Skips a DNS-encoded name (length-prefixed labels ending in a zero byte) starting at `name`;
// returns a pointer just past it (the start of the question's type/class fields), or NULL if
// it runs past req_end (malformed/truncated packet).
static char* skip_dns_name(char* name, char* req_end) {
  while (name < req_end && *name != 0) {
    name += (uint8_t)*name + 1;
  }
  return (name < req_end) ? name + 1 : NULL;
}

// Rewrites req (of req_len bytes, capacity buf_cap) in place into a DNS response answering
// every A question with s_answer_ip. Returns the response length, 0 for a non-standard query
// (nothing to answer), or -1 if the request is too short to even hold a header.
static int build_dns_reply(char* req, size_t req_len, size_t buf_cap) {
  if (req_len < sizeof(dns_header_t)) {
    return -1;
  }
  dns_header_t* header = (dns_header_t*)req;
  if ((header->flags & OPCODE_MASK) != 0) {
    return 0;
  }
  uint16_t qd_count = ntohs(header->qd_count);
  header->flags |= QR_FLAG;

  char* req_end = req + req_len;
  char* cur_qd = req + sizeof(dns_header_t);
  char* cur_ans = req + req_len;
  uint16_t ans_count = 0;

  for (int i = 0; i < qd_count; i++) {
    char* qd_start = cur_qd;
    char* after_name = skip_dns_name(cur_qd, req_end);
    if (!after_name || after_name + sizeof(dns_question_t) > req_end) {
      break;  // malformed/truncated question, stop here
    }
    dns_question_t* question = (dns_question_t*)after_name;
    cur_qd = after_name + sizeof(dns_question_t);
    if (ntohs(question->type) != QD_TYPE_A) {
      continue;
    }
    if ((size_t)(cur_ans - req) + sizeof(dns_answer_t) > buf_cap) {
      break;  // no room left for more answers
    }
    dns_answer_t* answer = (dns_answer_t*)cur_ans;
    answer->ptr_offset = htons(0xC000 | (qd_start - req));
    answer->type = question->type;
    answer->class = question->class;
    answer->ttl = htonl(ANS_TTL_SEC);
    answer->addr_len = htons(sizeof(s_answer_ip));
    answer->ip_addr = s_answer_ip;
    cur_ans += sizeof(dns_answer_t);
    ans_count++;
  }
  header->an_count = htons(ans_count);
  return (int)(cur_ans - req);
}

static void dns_server_task(void* arg) {
  int sock = (int)(intptr_t)arg;
  char req[DNS_MAX_LEN];
  while (1) {
    struct sockaddr_in6 source_addr;  // large enough for both IPv4 and IPv6 senders
    socklen_t socklen = sizeof(source_addr);
    int len = recvfrom(sock, req, sizeof(req), 0, (struct sockaddr*)&source_addr, &socklen);
    if (len <= 0) {
      continue;
    }
    int reply_len = build_dns_reply(req, len, sizeof(req));
    if (reply_len > 0) {
      sendto(sock, req, reply_len, 0, (struct sockaddr*)&source_addr, socklen);
    }
  }
}

esp_err_t dns_server_start(esp_ip4_addr_t ip) {
  s_answer_ip = ip.addr;

  int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (sock < 0) {
    ESP_LOGE(TAG, "Failed to create socket");
    return ESP_FAIL;
  }
  struct sockaddr_in addr = {
      .sin_family = AF_INET,
      .sin_port = htons(DNS_PORT),
      .sin_addr.s_addr = htonl(INADDR_ANY),
  };
  if (bind(sock, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
    ESP_LOGE(TAG, "Failed to bind DNS port %d", DNS_PORT);
    close(sock);
    return ESP_FAIL;
  }
  xTaskCreate(dns_server_task, "dns_server", 4096, (void*)(intptr_t)sock, 5, NULL);
  return ESP_OK;
}
