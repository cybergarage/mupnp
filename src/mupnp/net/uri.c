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

#include <mupnp/net/interface.h>
#include <mupnp/net/uri.h>
#include <mupnp/util/log.h>
#include <mupnp/util/string.h>
#include <string.h>

#if defined(MUPNP_HTTP_CURL)
#include <curl/curl.h>
#endif

/****************************************
 * mupnp_net_uri_new
 ****************************************/

mUpnpNetURI* mupnp_net_uri_new(void)
{
  mUpnpNetURI* uri;

  mupnp_log_debug_l4("Entering...\n");

  uri = (mUpnpNetURI*)malloc(sizeof(mUpnpNetURI));

  if (NULL != uri) {
    uri->uri = mupnp_string_new();
    uri->protocol = mupnp_string_new();
    uri->user = mupnp_string_new();
    uri->password = mupnp_string_new();
    uri->host = mupnp_string_new();
    uri->port = 0;
    uri->path = mupnp_string_new();
    uri->query = mupnp_string_new();
    uri->fragment = mupnp_string_new();
    uri->request = NULL;
    uri->queryDictionary = NULL;

    /**** Thanks for Theo Beisch (2005/08/25) ****/
    mupnp_string_setvalue(uri->path, MUPNP_NET_URI_DEFAULT_PATH);
  }

  mupnp_log_debug_l4("Leaving...\n");

  return uri;
}

/****************************************
 * mupnp_net_uri_delete
 ****************************************/

void mupnp_net_uri_delete(mUpnpNetURI* uri)
{
  mupnp_log_debug_l4("Entering...\n");

  mupnp_string_delete(uri->uri);
  mupnp_string_delete(uri->protocol);
  mupnp_string_delete(uri->user);
  mupnp_string_delete(uri->password);
  mupnp_string_delete(uri->host);
  mupnp_string_delete(uri->path);
  mupnp_string_delete(uri->query);
  mupnp_string_delete(uri->fragment);

  if (uri->request != NULL)
    mupnp_string_delete(uri->request);
  if (uri->queryDictionary != NULL)
    mupnp_dictionary_delete(uri->queryDictionary);

  free(uri);

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_net_uri_clear
 ****************************************/

void mupnp_net_uri_clear(mUpnpNetURI* uri)
{
  mupnp_log_debug_l4("Entering...\n");

  mupnp_string_clear(uri->uri);
  mupnp_string_clear(uri->protocol);
  mupnp_string_clear(uri->user);
  mupnp_string_clear(uri->password);
  mupnp_string_clear(uri->host);
  uri->port = 0;
  mupnp_string_clear(uri->path);
  mupnp_string_clear(uri->query);
  mupnp_string_clear(uri->fragment);
  if (uri->request != NULL) {
    mupnp_string_delete(uri->request);
    uri->request = NULL;
  }

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_net_uri_set
 ****************************************/

void mupnp_net_uri_setvalue(mUpnpNetURI* uri, const char* value)
{
  char* protocol;
  size_t uriLen;
  size_t currIdx;
  ssize_t protoIdx;
  ssize_t atIdx;
  ssize_t colonIdx;
  ssize_t shashIdx;
  char* host;
  ssize_t eblacketIdx;
  mUpnpString* hostStr;
  mUpnpString* portStr;
  size_t hostLen;
  ssize_t sharpIdx;
  ssize_t questionIdx;
  size_t queryLen;

  mupnp_log_debug_l4("Entering...\n");

  uriLen = mupnp_strlen(value);
  mupnp_net_uri_clear(uri);
  mupnp_net_uri_seturi(uri, value);

  currIdx = 0;

  /*** Protocol ****/
  protoIdx = mupnp_strstr(value, MUPNP_NET_URI_PROTOCOL_DELIM);
  if (0 < protoIdx) {
    mupnp_string_setnvalue(uri->protocol, value, protoIdx);
    currIdx += protoIdx + mupnp_strlen(MUPNP_NET_URI_PROTOCOL_DELIM);
  }

  /*** User (Password) ****/
  atIdx = mupnp_strstr(value + currIdx, MUPNP_NET_URI_USER_DELIM);
  if (0 < atIdx) {
    colonIdx = mupnp_strstr(value + currIdx, MUPNP_NET_URI_COLON_DELIM);
    /**** Thanks for Theo Beisch (2005/08/25) ****/
    if (0 < colonIdx && colonIdx < atIdx) {
      mupnp_string_setnvalue(uri->user, value + currIdx, colonIdx);
      mupnp_string_setnvalue(uri->password, value + currIdx + colonIdx + 1, atIdx - (colonIdx + 1));
    }
    else
      /* atIdx is already relative to (value + currIdx), so the length of
         the user part is atIdx itself. Subtracting currIdx here made the
         length underflow to a huge size_t whenever a protocol prefix was
         present (currIdx > 0), causing a heap buffer overflow. */
      mupnp_string_setnvalue(uri->user, value + currIdx, atIdx);
    currIdx += atIdx + 1;
  }

  /*** Host (Port) ****/
  shashIdx = mupnp_strstr(value + currIdx, MUPNP_NET_URI_SLASH_DELIM);
  if (0 < shashIdx) {
    mupnp_string_setnvalue(uri->host, value + currIdx, shashIdx);
    currIdx += shashIdx;
  }
  else if (mupnp_net_uri_isabsolute(uri) == true) {
    mupnp_string_setnvalue(uri->host, value + currIdx, mupnp_strlen(value) - currIdx);
    currIdx += mupnp_strlen(value) - currIdx;
  }
  host = mupnp_net_uri_gethost(uri);
  colonIdx = mupnp_strrchr(host, MUPNP_NET_URI_COLON_DELIM, 1);
  eblacketIdx = mupnp_strrchr(host, MUPNP_NET_URI_EBLACET_DELIM, 1);
  if (0 < colonIdx && eblacketIdx < colonIdx) {
    hostStr = mupnp_string_new();
    mupnp_string_setvalue(hostStr, host);
    hostLen = mupnp_string_length(hostStr);
    /**** host ****/
    mupnp_string_setnvalue(uri->host, mupnp_string_getvalue(hostStr), colonIdx);
    host = mupnp_net_uri_gethost(uri);
    /* host now points at the truncated value (colonIdx bytes long), so it
       must be indexed with its own length. Using the original hostLen here
       read past the end of the shortened buffer. */
    if (0 < colonIdx) {
      if (host[0] == '[' && host[colonIdx - 1] == ']')
        mupnp_string_setnvalue(uri->host, mupnp_string_getvalue(hostStr) + 1, colonIdx - 2);
    }
    /**** port ****/
    portStr = mupnp_string_new();
    mupnp_string_setnvalue(portStr, mupnp_string_getvalue(hostStr) + colonIdx + 1, hostLen - colonIdx - 1);
    uri->port = atoi(mupnp_string_getvalue(portStr));
    mupnp_string_delete(portStr);
    mupnp_string_delete(hostStr);
  }
  else {
    uri->port = MUPNP_NET_URI_KNKOWN_PORT;
    protocol = mupnp_net_uri_getprotocol(uri);
    if (mupnp_strcmp(protocol, MUPNP_NET_URI_PROTOCOL_HTTP) == 0)
      uri->port = MUPNP_NET_URI_DEFAULT_HTTP_PORT;
    if (mupnp_strcmp(protocol, MUPNP_NET_URI_PROTOCOL_FTP) == 0)
      uri->port = MUPNP_NET_URI_DEFAULT_FTP_PORT;
  }

  /* Decode an RFC 6874 zone index ("fe80::1%252" -> "fe80::1%2"). */
  host = mupnp_net_uri_gethost(uri);
  if (mupnp_net_isipv6address(host) == true) {
    char* zone = strstr(host, "%25");
    if (zone) {
      mUpnpString* decoded = mupnp_string_new();
      mupnp_string_setnvalue(decoded, host, (size_t)(zone - host) + 1);
      mupnp_string_addvalue(decoded, zone + 3);
      mupnp_string_setvalue(uri->host, mupnp_string_getvalue(decoded));
      mupnp_string_delete(decoded);
    }
  }

  /*
                Handle relative URL
        */
  if (mupnp_net_uri_isabsolute(uri) == false) {
    mupnp_string_addvalue(uri->path, value);
  }
  else {
    /* First set path simply to the rest of URI */
    mupnp_string_setnvalue(uri->path, value + currIdx, uriLen - currIdx);
  }

  /**** Path (Query/Fragment) ****/
  sharpIdx = mupnp_strstr(value + currIdx, MUPNP_NET_URI_SHARP_DELIM);
  if (0 <= sharpIdx) {
    mupnp_string_setnvalue(uri->path, value + currIdx, sharpIdx);
    mupnp_string_setnvalue(uri->fragment, value + currIdx + sharpIdx + 1, uriLen - (currIdx + sharpIdx + 1));
  }
  questionIdx = mupnp_strstr(value + currIdx, MUPNP_NET_URI_QUESTION_DELIM);
  /* A question mark inside the fragment is data, not a query delimiter.
     Subtracting an earlier fragment offset would underflow queryLen. */
  if (0 <= questionIdx && (sharpIdx < 0 || questionIdx < sharpIdx)) {
    mupnp_string_setnvalue(uri->path, value + currIdx, questionIdx);
    queryLen = uriLen - (currIdx + questionIdx + 1);
    if (0 <= sharpIdx)
      queryLen -= uriLen - (currIdx + sharpIdx);
    mupnp_string_setnvalue(uri->query, value + currIdx + questionIdx + 1, queryLen);
  }

  mupnp_log_debug_l4("Leaving...\n");
}

/* A missing (NULL) component is distinct from a present empty one. */
typedef struct {
  const char* data;
  size_t length;
} MupnpUriSpan;

typedef struct {
  MupnpUriSpan scheme, authority, path, query, fragment;
} MupnpUriReference;

static bool mupnp_net_uri_isschemechar(char c, bool first)
{
  return ('A' <= c && c <= 'Z') || ('a' <= c && c <= 'z')
      || (!first && (('0' <= c && c <= '9') || c == '+' || c == '-' || c == '.'));
}

/* RFC 3986 §3/Appendix B. Split before interpreting or copying components. */
static bool mupnp_net_uri_splitreference(const char* text, MupnpUriReference* ref)
{
  if (!text)
    return false;
  memset(ref, 0, sizeof(*ref));
  for (const unsigned char* p = (const unsigned char*)text; *p; p++) {
    if (*p <= ' ' || *p == 0x7F || *p == '\\')
      return false;
  }

  const char* fragment = strchr(text, '#');
  const char* end = fragment ? fragment : text + strlen(text);
  if (fragment)
    ref->fragment = (MupnpUriSpan) { fragment + 1, strlen(fragment + 1) };
  const char* query = memchr(text, '?', (size_t)(end - text));
  if (query) {
    ref->query = (MupnpUriSpan) { query + 1, (size_t)(end - query - 1) };
    end = query;
  }

  const char* p = text;
  for (; p < end && *p != '/' && *p != ':'; p++)
    ;
  if (p < end && *p == ':') {
    if (p == text)
      return false;
    for (const char* q = text; q < p; q++) {
      if (!mupnp_net_uri_isschemechar(*q, q == text))
        return false;
    }
    ref->scheme = (MupnpUriSpan) { text, (size_t)(p - text) };
    text = p + 1;
  }
  if (end - text >= 2 && text[0] == '/' && text[1] == '/') {
    text += 2;
    p = memchr(text, '/', (size_t)(end - text));
    if (!p)
      p = end;
    ref->authority = (MupnpUriSpan) { text, (size_t)(p - text) };
    text = p;
  }
  ref->path = (MupnpUriSpan) { text, (size_t)(end - text) };
  return true;
}

/* Drop the last output segment, including its preceding slash, if any. */
static size_t mupnp_net_uri_popsegment(const char* path, size_t output)
{
  while (output > 0 && path[output - 1] != '/')
    output--;
  return output > 0 ? output - 1 : 0;
}

/* Find the end of a segment, including one leading slash in the segment. */
static size_t mupnp_net_uri_segmentend(const char* path, size_t input, size_t length)
{
  size_t end = input + (path[input] == '/' ? 1 : 0);
  while (end < length && path[end] != '/')
    end++;
  return end;
}

/* RFC 3986 §5.2.4. Remove only literal dot segments. Other segments, including
   empty segments between repeated slashes and percent escapes, remain intact. */
static size_t mupnp_net_uri_removedotsegments(char* path, size_t length)
{
  size_t input = 0, output = 0;
  while (input < length) {
    const char* p = path + input;
    size_t n = length - input;

    /* A: Strip a leading "./" or "../". */
    if (n >= 2 && memcmp(p, "./", 2) == 0) {
      input += 2;
      continue;
    }
    if (n >= 3 && memcmp(p, "../", 3) == 0) {
      input += 3;
      continue;
    }

    /* B and C: Replace "/." or "/.." with "/"; for "/.." also pop. */
    if (n >= 3 && memcmp(p, "/./", 3) == 0) {
      input += 2;
      continue;
    }
    if (n >= 4 && memcmp(p, "/../", 4) == 0) {
      output = mupnp_net_uri_popsegment(path, output);
      input += 3;
      continue;
    }
    if (n == 3 && memcmp(p, "/..", 3) == 0) {
      output = mupnp_net_uri_popsegment(path, output);
      path[output++] = '/';
      break;
    }
    if (n == 2 && memcmp(p, "/.", 2) == 0) {
      path[output++] = '/';
      break;
    }

    /* D: Drop a remaining "." or "..". */
    if ((n == 1 && p[0] == '.') || (n == 2 && memcmp(p, "..", 2) == 0))
      break;

    /* E: Move the next segment to the output. */
    size_t end = mupnp_net_uri_segmentend(path, input, length);
    memmove(path + output, p, end - input);
    output += end - input;
    input = end;
  }
  path[output] = '\0';
  return output;
}

static bool mupnp_net_uri_setspan(mUpnpString* dest, MupnpUriSpan span)
{
  if (!span.data)
    return true;
  mupnp_string_setnvalue(dest, span.data, span.length);
  return mupnp_string_getvalue(dest) != NULL;
}

static bool mupnp_net_uri_splithostport(const char* host, const char* end, MupnpUriSpan* hostSpan, MupnpUriSpan* portSpan, bool* bracketed)
{
  if (host == end)
    return false;

  const char* port = NULL;
  const char* hostEnd;
  *bracketed = *host == '[';
  if (*bracketed) {
    host++;
    hostEnd = memchr(host, ']', (size_t)(end - host));
    if (!hostEnd || hostEnd == host || (hostEnd + 1 < end && hostEnd[1] != ':'))
      return false;
    if (hostEnd + 1 < end)
      port = hostEnd + 2;
  }
  else {
    hostEnd = memchr(host, ':', (size_t)(end - host));
    if (hostEnd)
      port = hostEnd + 1;
    else
      hostEnd = end;
    if (hostEnd == host)
      return false;
  }
  if (port && (port == end || memchr(port, ':', (size_t)(end - port))))
    return false;
  *hostSpan = (MupnpUriSpan) { host, (size_t)(hostEnd - host) };
  *portSpan = (MupnpUriSpan) { port, port ? (size_t)(end - port) : 0 };
  return true;
}

static bool mupnp_net_uri_parseport(MupnpUriSpan port, int* result)
{
  int number = 0;
  for (size_t i = 0; i < port.length; i++) {
    char digit = port.data[i];
    if (digit < '0' || digit > '9' || number > (65535 - (digit - '0')) / 10)
      return false;
    number = number * 10 + (digit - '0');
  }
  if (number == 0)
    return false;
  *result = number;
  return true;
}

static bool mupnp_net_uri_setauthority(mUpnpNetURI* uri, MupnpUriSpan authority)
{
  const char* host = authority.data;
  const char* end = host + authority.length;
  const char* delimiter = memchr(host, '@', authority.length);
  if (delimiter) {
    const char* colon = memchr(host, ':', (size_t)(delimiter - host));
    if (!mupnp_net_uri_setspan(uri->user, (MupnpUriSpan) { host, (size_t)((colon ? colon : delimiter) - host) }))
      return false;
    if (colon && !mupnp_net_uri_setspan(uri->password, (MupnpUriSpan) { colon + 1, (size_t)(delimiter - colon - 1) }))
      return false;
    host = delimiter + 1;
    if (memchr(host, '@', (size_t)(end - host)))
      return false;
  }
  MupnpUriSpan hostSpan, port;
  bool bracketed;
  if (!mupnp_net_uri_splithostport(host, end, &hostSpan, &port, &bracketed)
      || !mupnp_net_uri_setspan(uri->host, hostSpan))
    return false;
  if (bracketed) {
    /* Keep the URI encoding for recomposition, but use the decoded scope
       syntax expected by the socket layer. Do not decode path or query. */
    char* zone = strstr(mupnp_net_uri_gethost(uri), "%25");
    if (zone)
      memmove(zone + 1, zone + 3, strlen(zone + 3) + 1);
    if (zone)
      uri->host->valueSize -= 2;
  }

  if (port.data)
    return mupnp_net_uri_parseport(port, &uri->port);
  if (mupnp_streq(mupnp_net_uri_getprotocol(uri), "http"))
    uri->port = MUPNP_NET_URI_DEFAULT_HTTP_PORT;
  else if (mupnp_streq(mupnp_net_uri_getprotocol(uri), "https"))
    uri->port = 443;
  else if (mupnp_streq(mupnp_net_uri_getprotocol(uri), "ftp"))
    uri->port = MUPNP_NET_URI_DEFAULT_FTP_PORT;
  else
    uri->port = MUPNP_NET_URI_KNKOWN_PORT;
  return true;
}

static char* mupnp_net_uri_resolvepath(const MupnpUriReference* ref,
    const MupnpUriReference* inherited,
    size_t* mergedLength,
    MupnpUriSpan* query)
{
  MupnpUriSpan prefix = { 0 };
  MupnpUriSpan path = ref->path;
  *query = ref->query;
  bool removeDots = true;
  /* RFC 3986 §5.2.2/3: merge relative paths, not whole URIs. */
  if (!ref->scheme.data && !ref->authority.data) {
    if (ref->path.length == 0) {
      path = inherited->path;
      if (!query->data)
        *query = inherited->query;
      removeDots = false;
    }
    else if (ref->path.data[0] != '/') {
      prefix = inherited->path;
      if (prefix.length == 0)
        prefix = (MupnpUriSpan) { "/", 1 };
      else {
        while (prefix.length > 0 && prefix.data[prefix.length - 1] != '/')
          prefix.length--;
      }
    }
  }

  if (path.length > (size_t)-1 - prefix.length - 1)
    return NULL;
  size_t length = prefix.length + path.length;
  char* merged = malloc(length + 1);
  if (!merged)
    return NULL;
  if (prefix.length > 0)
    memcpy(merged, prefix.data, prefix.length);
  memcpy(merged + prefix.length, path.data, path.length);
  merged[length] = '\0';
  if (removeDots)
    length = mupnp_net_uri_removedotsegments(merged, length);

  *mergedLength = length;
  return merged;
}

mUpnpNetURI* mupnp_net_uri_resolvereference(const char* reference, const char* base)
{
  MupnpUriReference ref, inherited = { 0 };
  if (!mupnp_net_uri_splitreference(reference, &ref))
    return NULL;
  if (!ref.scheme.data && (!mupnp_net_uri_splitreference(base, &inherited) || !inherited.scheme.data || !inherited.authority.data))
    return NULL;

  MupnpUriSpan scheme = ref.scheme.data ? ref.scheme : inherited.scheme;
  MupnpUriSpan authority = ref.authority.data || ref.scheme.data ? ref.authority : inherited.authority;
  if (!authority.data || authority.length == 0)
    return NULL;

  size_t length;
  MupnpUriSpan query;
  char* merged = mupnp_net_uri_resolvepath(&ref, &inherited, &length, &query);
  if (!merged)
    return NULL;

  mUpnpNetURI* uri = mupnp_net_uri_new();
  if (!uri) {
    free(merged);
    return NULL;
  }
  bool ok = mupnp_net_uri_setspan(uri->protocol, scheme);
  if (ok) {
    for (char* p = mupnp_net_uri_getprotocol(uri); *p; p++) {
      if ('A' <= *p && *p <= 'Z')
        *p += 'a' - 'A';
    }
  }
  ok = ok && mupnp_net_uri_setauthority(uri, authority)
      && mupnp_net_uri_setspan(uri->path, (MupnpUriSpan) { merged, length })
      && mupnp_net_uri_setspan(uri->query, query)
      && mupnp_net_uri_setspan(uri->fragment, ref.fragment);
  free(merged);
  if (!ok) {
    mupnp_net_uri_delete(uri);
    return NULL;
  }
  mupnp_net_uri_rebuild(uri);
  return uri;
}

/****************************************
 * mupnp_net_uri_rebuild
 ****************************************/

void mupnp_net_uri_rebuild(mUpnpNetURI* uri)
{
  char portStr[32];
  const char* path = mupnp_net_uri_getpath(uri);
  const char* host = mupnp_net_uri_gethost(uri);
  bool absolute = mupnp_net_uri_hasprotocol(uri);
  mupnp_string_setvalue(uri->uri, "");

  if (absolute) {
    mupnp_string_addvalue(uri->uri, mupnp_net_uri_getprotocol(uri));
    mupnp_string_addvalue(uri->uri, MUPNP_NET_URI_PROTOCOL_DELIM);
    if (mupnp_net_uri_getuser(uri)) {
      mupnp_string_addvalue(uri->uri, mupnp_net_uri_getuser(uri));
      if (mupnp_net_uri_getpassword(uri)) {
        mupnp_string_addvalue(uri->uri, MUPNP_NET_URI_COLON_DELIM);
        mupnp_string_addvalue(uri->uri, mupnp_net_uri_getpassword(uri));
      }
      mupnp_string_addvalue(uri->uri, MUPNP_NET_URI_USER_DELIM);
    }
    if (host && host[0] != '[' && mupnp_net_isipv6address(host)) {
      const char* zone = strchr(host, '%');
      mupnp_string_addvalue(uri->uri, "[");
      if (zone) {
        mupnp_string_naddvalue(uri->uri, host, (size_t)(zone - host));
        mupnp_string_addvalue(uri->uri, "%25");
        mupnp_string_addvalue(uri->uri, zone + 1);
      }
      else
        mupnp_string_addvalue(uri->uri, host);
      mupnp_string_addvalue(uri->uri, "]");
    }
    else
      mupnp_string_addvalue(uri->uri, host);
    if (uri->port > 0) {
      mupnp_string_addvalue(uri->uri, MUPNP_NET_URI_COLON_DELIM);
      mupnp_string_addvalue(uri->uri, mupnp_int2str(uri->port, portStr, sizeof(portStr)));
    }
  }
  if (path && *path) {
    if (absolute && path[0] != '/')
      mupnp_string_addvalue(uri->uri, MUPNP_NET_URI_SLASH_DELIM);
    mupnp_string_addvalue(uri->uri, path);
  }
  if (mupnp_net_uri_getquery(uri) && (!path || !strchr(path, '?'))) {
    mupnp_string_addvalue(uri->uri, MUPNP_NET_URI_QUESTION_DELIM);
    mupnp_string_addvalue(uri->uri, mupnp_net_uri_getquery(uri));
  }
  if (mupnp_net_uri_getfragment(uri)) {
    mupnp_string_addvalue(uri->uri, MUPNP_NET_URI_SHARP_DELIM);
    mupnp_string_addvalue(uri->uri, mupnp_net_uri_getfragment(uri));
  }
}

/****************************************
 * mupnp_net_uri_getvalue
 ****************************************/

const char* mupnp_net_uri_getvalue(mUpnpNetURI* uri)
{
  mupnp_net_uri_rebuild(uri);
  return mupnp_string_getvalue(uri->uri);
}

/****************************************
 * mupnp_net_uri_getrequest
 ****************************************/

char* mupnp_net_uri_getrequest(mUpnpNetURI* uri)
{
  if (!uri)
    return NULL;
  char* path = mupnp_net_uri_getpath(uri);
  char* query = mupnp_net_uri_getquery(uri);
  if (path && *path && !query)
    return path;

  if (!uri->request)
    uri->request = mupnp_string_new();
  if (!uri->request)
    return NULL;
  mupnp_string_setvalue(uri->request, path && *path ? path : "/");
  if (query) {
    mupnp_string_addvalue(uri->request, MUPNP_NET_URI_QUESTION_DELIM);
    mupnp_string_addvalue(uri->request, query);
  }
  return mupnp_string_getvalue(uri->request);
}

/****************************************
 * mupnp_net_uri_isequivalent
 ****************************************/

bool mupnp_net_uri_isequivalent(const char* url, const char* relativeUrl)
{
  mUpnpNetURI* u;
  char* path;
  bool ret;

  u = mupnp_net_uri_new();
  mupnp_net_uri_set(u, url);

  path = mupnp_net_uri_getpath(u);
  ret = mupnp_strcmp(path, relativeUrl) == 0;

  mupnp_net_uri_delete(u);
  return ret;
}

/****************************************
 * mupnp_net_uri_isescapedstring
 ****************************************/

bool mupnp_net_uri_isescapedstring(char* buf, size_t bufSize)
{
  ssize_t idx;

  mupnp_log_debug_l4("Entering...\n");

  if (bufSize < 1)
    bufSize = mupnp_strlen(buf) + 1;

  /* We assume that the URI string is escaped, if it has at least one
           escaped character */

  /* First check that there is escaping character */
  idx = mupnp_strstr(buf, MUPNP_NET_URI_ESCAPING_CHAR);
  if (idx < 0 || idx > bufSize - 4)
    return false;

  /* Check that the next two characters are HEX */
  if (((buf[idx + 1] >= '0' && buf[idx + 1] <= '9') || (buf[idx + 1] >= 'a' && buf[idx + 1] <= 'f') || (buf[idx + 1] >= 'A' && buf[idx + 1] <= 'F')) && ((buf[idx + 2] >= '0' && buf[idx + 2] <= '9') || (buf[idx + 2] >= 'a' && buf[idx + 2] <= 'f') || (buf[idx + 2] >= 'A' && buf[idx + 2] <= 'F')))
    return true;

  mupnp_log_debug_l4("Leaving...\n");

  return false;
}

/****************************************
 * mupnp_net_uri_unescapestring
 ****************************************/

char* mupnp_net_uri_escapestring(char* buf, size_t bufSize, mUpnpString* retBuf)
{
#if defined(MUPNP_HTTP_CURL)
  char* tmp;
#else
  int n;
  unsigned char c;
  char hexChar[4];
#endif

  mupnp_log_debug_l4("Entering...\n");

  if (!retBuf)
    return NULL;

#if defined(MUPNP_HTTP_CURL)
  tmp = (bufSize < 1) ? curl_escape(buf, 0) : curl_escape(buf, bufSize);
  if (tmp == NULL) {
    mupnp_log_debug_s("Memory allocation problem!\n");
    return NULL;
  }
  mupnp_string_addvalue(retBuf, tmp);
  curl_free(tmp);
#else
  if (bufSize < 1)
    bufSize = mupnp_strlen(buf) + 1;

  for (n = 0; n < bufSize; n++) {
    c = (unsigned char)buf[n];
    if (!mupnp_net_uri_isalphanumchar(c)) {
#if defined(HAVE_SNPRINTF)
      snprintf(hexChar, sizeof(hexChar), "%%%02X", c);
#else
      sprintf(hexChar, "%%%02X", c);
#endif
      mupnp_string_naddvalue(retBuf, hexChar, 3);
    }
    else
      mupnp_string_naddvalue(retBuf, buf + n, 1);
  }

#endif

  mupnp_log_debug_l4("Leaving...\n");

  return mupnp_string_getvalue(retBuf);
}

/****************************************
 * mupnp_net_uri_escapestring
 ****************************************/

char* mupnp_net_uri_unescapestring(char* buf, size_t bufSize, mUpnpString* retBuf)
{
#if defined(MUPNP_HTTP_CURL)
  char* tmp;
#else
  int n;
  char hexStr[3];
  long hex;
  unsigned char c;
#endif
  int idx = 0;
#if defined(MUPNP_USE_NET_URI_ESCAPESTRING_SKIP)
  int tmpIdx = 0;
#endif

  mupnp_log_debug_l4("Entering...\n");

  if (!retBuf)
    return NULL;

  /* Check if URI is already escaped */
  if (mupnp_net_uri_isescapedstring(buf + idx, bufSize) == true)
    return buf;

/* We can safely assume that the non-path part is already escaped */
#if defined(MUPNP_USE_NET_URI_ESCAPESTRING_SKIP)
  idx = mupnp_strstr(buf, MUPNP_NET_URI_PROTOCOL_DELIM);
  if (idx > 0) {
    idx = idx + mupnp_strlen(MUPNP_NET_URI_PROTOCOL_DELIM);
    tmpIdx = mupnp_strstr(buf + idx, MUPNP_NET_URI_SLASH_DELIM);
    if (tmpIdx > 0)
      idx += tmpIdx + mupnp_strlen(MUPNP_NET_URI_SLASH_DELIM);
  }
  else {
    idx = 0;
  }
#endif

  if (bufSize < 1)
    bufSize = mupnp_strlen(buf) + 1;

#if defined(MUPNP_HTTP_CURL)
  tmp = curl_unescape(buf + idx, 0);
  if (tmp == NULL)
    return NULL;
  mupnp_string_addvalue(retBuf, tmp);
  mupnp_log_debug_s("%s ==> %s\n", buf + idx, tmp);
  curl_free(tmp);
#else
  for (n = 0; n < bufSize;) {
    c = (unsigned char)buf[n];
    if (buf[n] == '%' && mupnp_net_uri_isalphanumchar(buf[n + 1]) && mupnp_net_uri_isalphanumchar(buf[n + 2])) {
      hexStr[0] = buf[n + 1];
      hexStr[1] = buf[n + 2];
      hexStr[2] = '\0';
      hex = strtol(hexStr, NULL, 16);
      c = (unsigned char)hex;
      n += 3;
    }
    else
      n++;
    mupnp_string_naddvalue(retBuf, (char*)&c, 1);
  }
#endif

  mupnp_log_debug_l4("Leaving...\n");

  return mupnp_string_getvalue(retBuf);
}

/****************************************
 * mupnp_net_uri_getupnpbasepath
 ****************************************/

char* mupnp_net_uri_getupnpbasepath(mUpnpNetURI* locationURL)
{
  char *path, *c;
  ssize_t i;

  path = mupnp_strdup(mupnp_net_uri_getpath(locationURL));

  mupnp_log_debug_s("Mangling url string: %s\n", path);

  i = mupnp_strlen(path);

  if (0 >= i) {
    mupnp_log_debug("No base path, doing nothing.\n");
    return NULL;
  }

  /* Truncating out the "file name" from path */
  for (c = (path + --i); 0 <= i; c = (path + --i))
    if ('/' == *c) {
      *(path + i + 1) = '\0';
      mupnp_log_debug_s("Truncating string from place %d\n", i);
      break;
    }

  mupnp_log_debug_s("url string after mangling: %s\n", path);

  return path;
}

/****************************************
 * mupnp_net_uri_isreservedchar
 ****************************************/

bool mupnp_net_uri_isreservedchar(char c)
{
  if (c == ';' || c == '/' || c == '?' || c == ':' || c == '@' || c == '&' || c == '=' || c == '+' || c == '$' || c == ',')
    return true;
  return false;
}

/****************************************
 * mupnp_net_uri_isalphanumchar
 ****************************************/

bool mupnp_net_uri_isalphanumchar(char c)
{
  if ('a' <= c && c <= 'z')
    return true;
  if ('A' <= c && c <= 'Z')
    return true;
  if ('0' <= c && c <= '9')
    return true;
  return false;
}

/****************************************
 * mupnp_net_uri_isunreservedchar
 ****************************************/

bool mupnp_net_uri_isunreservedchar(char c)
{
  if (mupnp_net_uri_isalphanumchar(c))
    return true;
  if (c == '-' || c == '_' || c == '.' || c == '!' || c == '~' || c == '*' || c == '^' || c == '(' || c == ')')
    return true;
  return false;
}

/****************************************
 * mupnp_net_uri_isescapedchar
 ****************************************/

bool mupnp_net_uri_isescapechar(char c)
{
  if (mupnp_net_uri_isreservedchar(c))
    return false;
  if (mupnp_net_uri_isunreservedchar(c))
    return false;
  return true;
}

/****************************************
 * mupnp_net_uri_getquerydictionary
 ****************************************/

mUpnpDictionary* mupnp_net_uri_getquerydictionary(mUpnpNetURI* uri)
{
  char* query;
  size_t queryOffset;
  ssize_t eqIdx, ampIdx;
  mUpnpString* paramName;
  mUpnpString* paramValue;

  if (NULL == uri->queryDictionary)
    uri->queryDictionary = mupnp_dictionary_new();

  paramName = mupnp_string_new();
  paramValue = mupnp_string_new();

  query = mupnp_net_uri_getquery(uri);
  queryOffset = 0;

  eqIdx = mupnp_strstr(query, "=");
  while (0 < eqIdx) {
    bool isLastParam = false;
    ampIdx = mupnp_strstr(query + queryOffset, "&");
    if (ampIdx <= 0) {
      ampIdx = mupnp_strstr(query + queryOffset, "#");
      if (ampIdx <= 0) {
        /* No further separator: this is the final parameter. */
        ampIdx = mupnp_strlen(query + queryOffset);
        isLastParam = true;
      }
    }
    if (ampIdx <= eqIdx)
      break;
    mupnp_string_setnvalue(paramName, query + queryOffset, eqIdx);
    mupnp_string_setnvalue(paramValue, query + queryOffset + eqIdx + 1, (ampIdx - eqIdx - 1));
    mupnp_dictionary_setvalue(uri->queryDictionary, mupnp_string_getvalue(paramName), mupnp_string_getvalue(paramValue));
    /* Stop after the last parameter. Otherwise queryOffset would advance
       past the terminating '\0' and the next mupnp_strstr() would read
       beyond the end of the query buffer. */
    if (isLastParam)
      break;
    queryOffset += ampIdx + 1;
    eqIdx = mupnp_strstr(query + queryOffset, "=");
  }

  mupnp_string_delete(paramName);
  mupnp_string_delete(paramValue);

  return uri->queryDictionary;
}
