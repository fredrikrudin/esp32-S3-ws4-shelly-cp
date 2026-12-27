// esp32-S3-ws4-shelly-cp v0.3.0
/* Shelly Gen2/3/4 passwords: SHA-256 digest authentication.

   A device with a password answers 401 with a challenge (realm = device id,
   a nonce). The answer to it is
     ha1      = SHA256("admin:" realm ":" password)
     ha2      = SHA256(method ":" uri)          over HTTP, e.g. "GET:/rpc/Switch.Set?id=0&on=true"
              = SHA256("dummy_method:dummy_uri") over Bluetooth (and other RPC channels)
     response = SHA256(ha1 ":" nonce ":" nc ":" cnonce ":auth:" ha2)
   nc counts the requests made with one nonce ("00000001", "00000002" ...), so a
   challenge is kept per device and used again until the device sends a new one.
   https://shelly-api-docs.shelly.cloud/gen2/General/Authentication */
#include "app.h"
#include "mbedtls/sha256.h"
#include "esp_random.h"

static void sha256_hex(const char *s, char out[65]) {
  uint8_t h[32];
  mbedtls_sha256((const unsigned char *)s, strlen(s), h, 0);
  for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", h[i]);
  out[64] = 0;
}

void digest_answer(const char *pass, DigestChallenge &ch, const char *ha2_input, DigestAnswer &out) {
  char buf[256], ha1[65], ha2[65];
  snprintf(buf, sizeof(buf), "admin:%s:%s", ch.realm, pass);
  sha256_hex(buf, ha1);
  sha256_hex(ha2_input, ha2);
  ch.nc++;
  snprintf(out.nc, sizeof(out.nc), "%08x", (unsigned)ch.nc);
  snprintf(out.cnonce, sizeof(out.cnonce), "%lu", (unsigned long)(esp_random() % 1000000000UL));  // a number: the RPC form wants one
  snprintf(buf, sizeof(buf), "%s:%s:%s:%s:auth:%s", ha1, ch.nonce, out.nc, out.cnonce, ha2);
  sha256_hex(buf, out.response);
}

/* The value after key, quoted or not, in a header or an escaped JSON string:
   realm="shellyplus1-a8032ab91f20"   \"nonce\": 1625038762   \"nonce\": \"Qm9n...\" */
static bool take(const char *src, const char *key, char *out, size_t n) {
  const char *p = strstr(src, key);
  while (p && p > src && (isalnum((unsigned char)p[-1]) || p[-1] == '_')) p = strstr(p + 1, key);  // "nonce" not "cnonce"
  if (!p) return false;
  p += strlen(key);
  while (*p == '\\' || *p == '"' || *p == ':' || *p == '=' || *p == ' ') p++;
  size_t k = 0;
  while (p[k] && p[k] != '"' && p[k] != '\\' && p[k] != ',' && p[k] != '}' && k + 1 < n) {
    out[k] = p[k];
    k++;
  }
  out[k] = 0;
  return k > 0;
}

bool digest_parse(const char *src, DigestChallenge &ch) {
  DigestChallenge c;
  memset(&c, 0, sizeof(c));
  if (!src || !take(src, "realm", c.realm, sizeof(c.realm)) || !take(src, "nonce", c.nonce, sizeof(c.nonce))) return false;
  c.valid = true;
  ch = c;
  return true;
}

/* The last challenge per device (host name or Bluetooth address), shared by the
   WiFi worker, the network task (the probe) and the Bluetooth worker, so most
   requests need no extra 401 round trip. */
#define AUTH_SLOTS 8
static struct {
  char host[40];
  DigestChallenge ch;
} auth_cache[AUTH_SLOTS];
static portMUX_TYPE auth_mux = portMUX_INITIALIZER_UNLOCKED;

bool auth_cache_get(const char *host, DigestChallenge &ch) {
  bool ok = false;
  portENTER_CRITICAL(&auth_mux);
  for (auto &e : auth_cache)
    if (e.ch.valid && !strcmp(e.host, host)) {
      ch = e.ch;
      ok = true;
      break;
    }
  portEXIT_CRITICAL(&auth_mux);
  return ok;
}

void auth_cache_put(const char *host, const DigestChallenge &ch) {
  portENTER_CRITICAL(&auth_mux);
  int slot = -1;
  for (int i = 0; i < AUTH_SLOTS && slot < 0; i++)
    if (!strcmp(auth_cache[i].host, host)) slot = i;
  for (int i = 0; i < AUTH_SLOTS && slot < 0; i++)
    if (!auth_cache[i].ch.valid) slot = i;
  if (slot < 0) slot = esp_random() % AUTH_SLOTS;
  strlcpy(auth_cache[slot].host, host, sizeof(auth_cache[slot].host));
  auth_cache[slot].ch = ch;
  portEXIT_CRITICAL(&auth_mux);
}

