/******************************************************************
 *
 * mUPnP for C
 *
 * Copyright (C) Satoshi Konno 2005
 * Copyright (C) 2006 Nokia Corporation. All rights reserved.
 *
 * This is licensed under BSD-style license, see file COPYING.
 *
 ******************************************************************/

/* Some C libraries expose fopen_s only when Annex K is requested. */
#ifndef __STDC_WANT_LIB_EXT1__
#define __STDC_WANT_LIB_EXT1__ 1
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <mupnp/util/log.h>
#include <mupnp/util/mutex.h>

#if defined(_MSC_VER) && (defined(WIN32) || defined(WINCE))
#include <Windows.h>
#elif defined(WIN32) || defined(WINCE)
#include <windows.h>
#endif

#if defined(WIN32)
#define snprintf _snprintf
#define vsnprintf _vsnprintf
#endif

#if defined(WIN32) && !defined(WINCE)
static SRWLOCK logMutex = SRWLOCK_INIT;
#define mupnp_log_lock() AcquireSRWLockExclusive(&logMutex)
#define mupnp_log_unlock() ReleaseSRWLockExclusive(&logMutex)
#elif defined(WINCE) || defined(BTRON) || defined(ITRON) || defined(TENGINE)
#include <stdatomic.h>
static atomic_flag logMutex = ATOMIC_FLAG_INIT;
static void mupnp_log_lock(void)
{
  while (atomic_flag_test_and_set(&logMutex)) {
    /* Only the current owner can release the lock. */
  }
}
#define mupnp_log_unlock() atomic_flag_clear(&logMutex)
#else
static pthread_mutex_t logMutex = PTHREAD_MUTEX_INITIALIZER;
#define mupnp_log_lock() pthread_mutex_lock(&logMutex)
#define mupnp_log_unlock() pthread_mutex_unlock(&logMutex)
#endif

#if defined(_MSC_VER)
#define LOG_THREAD_LOCAL __declspec(thread)
#else
#define LOG_THREAD_LOCAL _Thread_local
#endif

struct Handler {
  struct Handler* next;
  mUpnpLogJSONLHandler callback;
  mUpnpLogContextRelease release;
  void* context;
  char* fileName; /* NULL for the application callback. */
  unsigned refs;
  int mask;
  int safeOnly;
};

static struct Handler* targets;
static LOG_THREAD_LOCAL int insideHandler;
static uint64_t diagnosticId;

static void mupnp_log_release_handler(struct Handler* target)
{
  if (!target)
    return;
  mupnp_log_lock();
  unsigned remaining = --target->refs;
  mupnp_log_unlock();
  if (!remaining) {
    if (target->release)
      target->release(target->context);
    free(target->fileName);
    free(target);
  }
}

int mupnp_log_set_jsonl_handler(mUpnpLogJSONLHandler callback, void* context,
    mUpnpLogContextRelease release, int severityMask, int shareSafeOnly)
{
  struct Handler* target = NULL;
  if (callback) {
    target = calloc(1, sizeof(*target));
    if (!target)
      return -1;
    target->callback = callback;
    target->release = release;
    target->context = context;
    target->refs = 1;
    target->mask = severityMask;
    target->safeOnly = shareSafeOnly;
  }
  mupnp_log_lock();
  struct Handler** link = &targets;
  while (*link && (*link)->fileName)
    link = &(*link)->next;
  struct Handler* previous = *link;
  if (previous)
    *link = previous->next;
  if (target) {
    target->next = targets;
    targets = target;
  }
  mupnp_log_unlock();
  mupnp_log_release_handler(previous);
  return 1;
}

static int mupnp_log_target_enabled(const struct Handler* target, int severity, int safe)
{
  return severity && (severity & target->mask) == severity
      && (safe || !target->safeOnly) && (!insideHandler || target->fileName);
}

static int mupnp_log_has_enabled_target(int severity, int safe)
{
  mupnp_log_lock();
  int enabled = 0;
  for (struct Handler* target = targets; target && !enabled; target = target->next)
    enabled = mupnp_log_target_enabled(target, severity, safe);
  mupnp_log_unlock();
  return enabled;
}

int mupnp_log_is_enabled(int severity)
{
  return mupnp_log_has_enabled_target(severity, 0);
}

int mupnp_log_discovery_enabled(void)
{
  return mupnp_log_has_enabled_target(SEV_INFO, 1);
}

uint64_t mupnp_log_next_diagnostic_id(void)
{
  mupnp_log_lock();
  if (++diagnosticId == 0)
    ++diagnosticId;
  uint64_t result = diagnosticId;
  mupnp_log_unlock();
  return result;
}

static void mupnp_log_file_line(const char* line, size_t size, void* context)
{
  (void)size;
  fputs(line, context);
}

static void mupnp_log_close_file(void* context)
{
  fclose(context);
}

static FILE* mupnp_log_open_target(const char* name)
{
  if (strcmp(name, "stdout") == 0)
    return stdout;
  if (strcmp(name, "stderr") == 0)
    return stderr;

#if defined(HAVE_FOPEN_S) && HAVE_FOPEN_S
  FILE* file = NULL;
  if (fopen_s(&file, name, "w") != 0)
    return NULL;
  return file;
#else
  return fopen(name, "w");
#endif
}

int mupnp_log_add_target(const char* name, int mask)
{
  if (!name || !*name)
    return -1;
  struct Handler* target = calloc(1, sizeof(*target));
  if (!target)
    return -1;
  size_t nameSize = strlen(name) + 1;
  target->fileName = malloc(nameSize);
  if (!target->fileName) {
    free(target);
    return -1;
  }
  memcpy(target->fileName, name, nameSize);
  mupnp_log_lock();
  for (struct Handler* old = targets; old; old = old->next) {
    if (old->fileName && strcmp(name, old->fileName) == 0) {
      old->mask |= mask;
      mupnp_log_unlock();
      free(target->fileName);
      free(target);
      return 1;
    }
  }
  FILE* file = mupnp_log_open_target(name);
  if (!file) {
    mupnp_log_unlock();
    free(target->fileName);
    free(target);
    return -1;
  }
  target->context = file;
  target->callback = mupnp_log_file_line;
  target->release = (file == stdout || file == stderr) ? NULL : &mupnp_log_close_file;
  target->refs = 1;
  target->mask = mask;
  target->next = targets;
  targets = target;
  mupnp_log_unlock();
  return 1;
}

int mupnp_log_clear_targets(void)
{
  mupnp_log_lock();
  struct Handler* removed = NULL;
  struct Handler** link = &targets;
  while (*link) {
    struct Handler* target = *link;
    if (!target->fileName) {
      link = &target->next;
      continue;
    }
    *link = target->next;
    target->next = removed;
    removed = target;
  }
  mupnp_log_unlock();
  while (removed) {
    struct Handler* next = removed->next;
    mupnp_log_release_handler(removed);
    removed = next;
  }
  return 1;
}

/* Deprecated text-format setting; JSONL has fixed framing. */
void mupnp_log_set_separator(const char* separator)
{
  (void)separator;
}

static int mupnp_log_utc_time(struct tm* utc)
{
#if defined(WIN32) || defined(WINCE)
  SYSTEMTIME systemTime;
  GetSystemTime(&systemTime);
  memset(utc, 0, sizeof(*utc));
  utc->tm_year = systemTime.wYear - 1900;
  utc->tm_mon = systemTime.wMonth - 1;
  utc->tm_mday = systemTime.wDay;
  utc->tm_hour = systemTime.wHour;
  utc->tm_min = systemTime.wMinute;
  utc->tm_sec = systemTime.wSecond;
  return 1;
#else
  time_t now = time(NULL);
  if (now == (time_t)-1)
    return 0;
#if defined(BTRON) || defined(ITRON) || defined(TENGINE)
  /* Legacy runtimes may only provide ISO C gmtime. Copy within the
   * logger lock so formatting never reads its shared object. */
  mupnp_log_lock();
  const struct tm* value = gmtime(&now);
  int ok = value != NULL;
  if (ok)
    *utc = *value;
  mupnp_log_unlock();
  return ok;
#else
  return gmtime_r(&now, utc) != NULL;
#endif
#endif
}

static void mupnp_log_utc_timestamp(char output[21])
{
  struct tm utc;
  if (!mupnp_log_utc_time(&utc) || !strftime(output, 21, "%Y-%m-%dT%H:%M:%SZ", &utc))
    memcpy(output, "1970-01-01T00:00:00Z", 21);
}

static void mupnp_log_emit_line(int severity, int safe, const char* line)
{
  struct Handler* local[8];
  struct Handler** captured = local;
  size_t count = 0;
  mupnp_log_lock();
  for (struct Handler* target = targets; target; target = target->next)
    if (mupnp_log_target_enabled(target, severity, safe))
      ++count;
  if (count > sizeof(local) / sizeof(local[0])) {
    captured = calloc(count, sizeof(*captured));
    if (!captured) {
      mupnp_log_unlock();
      return;
    }
  }
  size_t next = 0;
  for (struct Handler* target = targets; target; target = target->next) {
    if (mupnp_log_target_enabled(target, severity, safe)) {
      ++target->refs;
      captured[next++] = target;
    }
  }
  mupnp_log_unlock();
  size_t length = strlen(line);
  for (size_t index = 0; index < count; ++index) {
    struct Handler* target = captured[index];
    int previous = insideHandler;
    if (!target->fileName)
      insideHandler = 1;
    target->callback(line, length, target->context);
    insideHandler = previous;
    mupnp_log_release_handler(target);
  }
  if (captured != local)
    free(captured);
}

static size_t mupnp_log_utf8_leader_width(unsigned char byte)
{
  if (byte >= 0xC2 && byte <= 0xDF)
    return 2;
  if (byte >= 0xE0 && byte <= 0xEF)
    return 3;
  if (byte >= 0xF0 && byte <= 0xF4)
    return 4;
  return 0;
}

static size_t mupnp_log_utf8_width(const unsigned char* bytes, size_t remaining)
{
  unsigned char c = bytes[0];
  size_t width = mupnp_log_utf8_leader_width(c);
  if (width > remaining)
    return 0;
  for (size_t i = 1; i < width; ++i)
    if ((bytes[i] & 0xC0) != 0x80)
      return 0;
  if (width > 1 && ((c == 0xE0 && bytes[1] < 0xA0) || (c == 0xED && bytes[1] >= 0xA0)
      || (c == 0xF0 && bytes[1] < 0x90) || (c == 0xF4 && bytes[1] >= 0x90)))
    return 0;
  return width;
}

/* Writes at most six bytes per input byte and returns the next output byte. */
static char* mupnp_log_escape_message(char* output, const unsigned char* bytes, size_t count)
{
  static const char hex[] = "0123456789abcdef";
  const unsigned char* end = bytes + count;
  while (bytes < end) {
    unsigned char c = *bytes;
    if (c < 0x20) {
      memcpy(output, "\\u00", 4);
      output[4] = hex[c >> 4];
      output[5] = hex[c & 15];
      output += 6;
    }
    else if (c == '"' || c == '\\') {
      *output++ = '\\'; *output++ = (char)c;
    }
    else if (c < 0x80) {
      *output++ = (char)c;
    }
    else {
      size_t width = mupnp_log_utf8_width(bytes, (size_t)(end - bytes));
      if (width) {
        memcpy(output, bytes, width);
        output += width;
        bytes += width;
        continue;
      }
      memcpy(output, "\\ufffd", 6);
      output += 6;
    }
    ++bytes;
  }
  return output;
}

void mupnp_log_print(int severity, const char* file, int lineN, const char* function, const char* format, ...)
{
  (void)file; (void)lineN; (void)function;
  if (!format)
    return;
  if (!mupnp_log_is_enabled(severity))
    return;
  char message[MAX_LOG_STRING];
  char timestamp[21];
  va_list args;
  va_start(args, format);
  message[0] = '\0';
  int produced = vsnprintf(message, sizeof(message), format, args);
  va_end(args);
  message[sizeof(message) - 1] = '\0';
  size_t count = produced < 0 ? strlen(message) : (size_t)produced;
  if (count >= sizeof(message))
    count = sizeof(message) - 1;
  /* Bound the allocation by the truncated input and worst-case JSON escape.
   * Keep the expanded output off the stack on embedded workers. */
  const size_t maxEscaped = count * 6;
  const size_t capacity = maxEscaped + 128;
  char* json = malloc(capacity);
  if (!json)
    return;
  mupnp_log_utc_timestamp(timestamp);
  int prefix = snprintf(json, capacity, "{\"schema_version\":1,\"timestamp\":\"%s\",\"severity\":%d,\"event\":\"message\",\"message\":\"",
      timestamp, severity);
  if (prefix >= 0 && (size_t)prefix <= capacity - maxEscaped - sizeof("\"}\n")) {
    char* end = mupnp_log_escape_message(json + prefix, (const unsigned char*)message, count);
    memcpy(end, "\"}\n", sizeof("\"}\n"));
    mupnp_log_emit_line(severity, 0, json);
  }
  free(json);
}

static int mupnp_log_is_allowed_literal(const char* value, const char* const* allowed)
{
  if (!value)
    return 0;
  for (; *allowed; ++allowed)
    if (strcmp(value, *allowed) == 0)
      return 1;
  return 0;
}

void mupnp_log_discovery_event(int severity, const mUpnpLogDiscoveryEvent* event)
{
  mupnp_log_discovery_event_with_origin(severity, event, NULL);
}

void mupnp_log_discovery_event_with_origin(int severity, const mUpnpLogDiscoveryEvent* event, const char* origin)
{
  if (!event)
    return;
  char timestamp[21];
  char json[512];
  char detail[100] = "";
  static const char* const events[] = { "ssdp_ingress", "device_description", "service_description", "candidate_terminal", NULL };
  static const char* const outcomes[] = { "received", "unavailable_url", "transport_failure", "http_failure", "parse_failure", "parsed",
    "registered", "updated", "existing", "skipped", NULL };
  static const char* const reasons[] = { "incomplete_advertisement", "stopping", "duplicate_pending", "allocation_failed",
    "description_failed", "scpd_failed", "identity_mismatch", "superseded", "duplicate_root", "queue_full", NULL };
  static const char* const origins[] = { "notify", "search_response", "injected", NULL };
  if (!mupnp_log_is_allowed_literal(event->event, events)
      || !mupnp_log_is_allowed_literal(event->outcome, outcomes)
      || (event->reason && !mupnp_log_is_allowed_literal(event->reason, reasons)))
    return;
  if (origin && strcmp(event->event, "ssdp_ingress") == 0
      && mupnp_log_is_allowed_literal(origin, origins))
    snprintf(detail, sizeof(detail), ",\"origin\":\"%s\"", origin);
  mupnp_log_utc_timestamp(timestamp);
  if (event->httpStatus >= 100 && event->httpStatus <= 599)
    snprintf(detail, sizeof(detail), ",\"http_status\":%d", event->httpStatus);
  if (event->reason) {
    size_t used = strlen(detail);
    snprintf(detail + used, sizeof(detail) - used, ",\"reason\":\"%s\"", event->reason);
  }
  snprintf(json, sizeof(json), "{\"schema_version\":1,\"timestamp\":\"%s\",\"severity\":%d,\"scope\":%llu,\"scan\":%llu,\"candidate\":%llu,\"event\":\"%s\",\"outcome\":\"%s\"%s}\n",
      timestamp, severity, (unsigned long long)event->scope, (unsigned long long)event->scan,
      (unsigned long long)event->candidate, event->event, event->outcome, detail);
  mupnp_log_emit_line(severity, 1, json);
}

static const char* mupnp_log_ssdp_listener_state(mUpnpLogSsdpListenerState state)
{
  switch (state) {
  case MUPNP_SSDP_LISTENER_NOT_STARTED: return "not_started";
  case MUPNP_SSDP_LISTENER_FAILED: return "failed";
  case MUPNP_SSDP_LISTENER_READY: return "ready";
  default: return "unknown";
  }
}

void mupnp_log_ssdp_transport_summary(const mUpnpLogSsdpTransportSummary* summary)
{
  if (!summary || !summary->scope || !summary->scan || !mupnp_log_discovery_enabled())
    return;

  char timestamp[21];
  char json[384];
  char sends[112] = "";
  if (summary->sendAvailable)
    snprintf(sends, sizeof(sends), ",\"send_attempted\":%u,\"send_succeeded\":%u,\"send_failed\":%u",
        summary->sendAttempted, summary->sendSucceeded, summary->sendFailed);
  mupnp_log_utc_timestamp(timestamp);
  snprintf(json, sizeof(json),
      "{\"schema_version\":1,\"timestamp\":\"%s\",\"severity\":%d,\"scope\":%llu,\"scan\":%llu,"
      "\"candidate\":0,\"event\":\"ssdp_transport_summary\",\"listener_state\":\"%s\","
      "\"search_calls\":%u,\"responses_observed\":%u%s}\n",
      timestamp, SEV_INFO, (unsigned long long)summary->scope, (unsigned long long)summary->scan,
      mupnp_log_ssdp_listener_state(summary->listenerState), summary->searchCalls, summary->responsesObserved, sends);
  mupnp_log_emit_line(SEV_INFO, 1, json);
}

#if defined(WIN32) || defined(WINCE)
static void mupnp_log_legacy_vprint(int severity, const char* format, va_list args)
{
  char buffer[MAX_LOG_STRING] = "";
  vsnprintf(buffer, sizeof(buffer), format, args);
  buffer[sizeof(buffer) - 1] = '\0';
  mupnp_log_print(severity, "", 0, "", "%s", buffer);
}

/* Each symbol remains exported. Parenthesized declarators prevent the
 * function-like logging macros from expanding in these definitions. */
#define MUPNP_LOG_DEFINE_LEGACY_FUNCTION(name, severity) \
  void (name)(const char* format, ...) \
  { \
    if (!format || !mupnp_log_is_enabled(severity)) \
      return; \
    va_list args; \
    va_start(args, format); \
    mupnp_log_legacy_vprint(severity, format, args); \
    va_end(args); \
  }

MUPNP_LOG_DEFINE_LEGACY_FUNCTION(mupnp_log_error, SEV_ERROR)
MUPNP_LOG_DEFINE_LEGACY_FUNCTION(mupnp_log_warning, SEV_WARNING)
MUPNP_LOG_DEFINE_LEGACY_FUNCTION(mupnp_log_info, SEV_INFO)
MUPNP_LOG_DEFINE_LEGACY_FUNCTION(mupnp_log_debug, SEV_DEBUG_L1)
MUPNP_LOG_DEFINE_LEGACY_FUNCTION(mupnp_log_debug_l4, SEV_DEBUG_L4)
MUPNP_LOG_DEFINE_LEGACY_FUNCTION(mupnp_log_debug_l5, SEV_DEBUG_L5)
MUPNP_LOG_DEFINE_LEGACY_FUNCTION(mupnp_log_debug_s, SEV_DEBUG_L2)
MUPNP_LOG_DEFINE_LEGACY_FUNCTION(mupnp_log_debug_a, SEV_DEBUG_L3)
#endif
