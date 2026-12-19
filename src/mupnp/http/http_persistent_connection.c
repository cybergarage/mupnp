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

#include <mupnp/http/http.h>
#include <mupnp/net/socket.h>
#include <mupnp/util/list.h>
#include <mupnp/util/log.h>
#include <mupnp/util/mutex.h>
#include <mupnp/util/time.h>

#include "../util/list_internal.h"

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef MUPNP_HTTP_CURL
#include <curl/curl.h>
#endif

#define MUPNP_HTTP_PERSISTENT_CACHE_SIZE 5
#define MUPNP_HTTP_PERSISTENT_TIMEOUT_PERIOD 60

typedef struct _mUpnpHttpPersistentConnection {
  MUPNP_LIST_STRUCT_MEMBERS

  mUpnpString* host;
  int port;
  void* cacheData;

  mUpnpTime timestamp;

} mUpnpHttpPersistentConnection, mUpnpHttpPersistentConnectionList;

static mUpnpHttpPersistentConnectionList* cache = NULL;
static mUpnpMutex* persistentConnectionMutex = NULL;

/****************************************
 * mupnp_http_persistentconnection_init
 ****************************************/

bool mupnp_http_persistentconnection_init(void)
{
  mupnp_log_debug_l4("Entering...\n");

  if (cache == NULL) {
    persistentConnectionMutex = mupnp_mutex_new();

    if (persistentConnectionMutex == NULL)
      return false;

    mupnp_http_persistentconnection_lock();
    cache = (mUpnpHttpPersistentConnectionList*)malloc(sizeof(mUpnpHttpPersistentConnectionList));

    if (cache == NULL) {
      if (persistentConnectionMutex != NULL) {
        mupnp_http_persistentconnection_unlock();
        mupnp_mutex_delete(persistentConnectionMutex);
        persistentConnectionMutex = NULL;
      }
      return false;
    }

    mupnp_list_header_init((mUpnpList*)cache);

    cache->host = NULL;
    cache->port = 0;
    cache->cacheData = NULL;

    cache->timestamp = 0;

    mupnp_http_persistentconnection_unlock();
  }

  mupnp_log_debug_l4("Leaving...\n");

  return true;
}

/****************************************
 * mupnp_http_persistentconnection_new
 ****************************************/

mUpnpHttpPersistentConnection* mupnp_http_persistentconnection_new(void)
{
  mUpnpHttpPersistentConnection* newNode;

  mupnp_log_debug_l4("Entering...\n");

  newNode = (mUpnpHttpPersistentConnection*)malloc(sizeof(mUpnpHttpPersistentConnection));

  if (NULL != newNode) {
    mupnp_list_node_init((mUpnpList*)newNode);
    newNode->host = mupnp_string_new();
    if (!newNode->host) {
      free(newNode);
      return NULL;
    }
    newNode->port = 0;
    newNode->cacheData = NULL;

    newNode->timestamp = 0;
  }

  mupnp_log_debug_l4("Leaving...\n");

  return newNode;
}

/****************************************
 * mupnp_http_persistentconnection_delete
 ****************************************/

static void mupnp_http_persistentconnection_delete_data(void* data)
{
  if (!data)
    return;
#if !defined(MUPNP_HTTP_CURL)
  mupnp_socket_delete((mUpnpSocket*)data);
#else
  curl_easy_cleanup((CURL*)data);
#endif
}

void mupnp_http_persistentconnection_delete(mUpnpHttpPersistentConnection* node)
{
  mupnp_log_debug_l4("Entering...\n");

  mupnp_string_delete(node->host);
  mupnp_http_persistentconnection_delete_data(node->cacheData);
  free(node);

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_http_persistentconnection_get
 ****************************************/

void* mupnp_http_persistentconnection_get(char* host, int port)
{
  mUpnpHttpPersistentConnection* node;
  mUpnpTime sysTime = mupnp_getcurrentsystemtime();
  bool iterate;

  mupnp_log_debug_l4("Entering...\n");

  /* If we dont have cache, then just exit */
  if (cache == NULL) {
    mupnp_log_debug("(get) No cache! Persistent connections not initialized?\n");
    return NULL;
  }

  /* Clear all expired nodes */
  do {
    iterate = false;
    for (node = (mUpnpHttpPersistentConnection*)mupnp_list_gets((mUpnpList*)cache);
         node != NULL;
         node = (mUpnpHttpPersistentConnection*)mupnp_list_next((mUpnpList*)node)) {
      if (sysTime > node->timestamp + MUPNP_HTTP_PERSISTENT_TIMEOUT_PERIOD) {
        mupnp_log_debug_s("Timeout for persistent HTTP Connection to %s:%d "
                          "(timestamp: %d)\n",
            mupnp_string_getvalue(node->host),
            node->port,
            node->timestamp);
        mupnp_list_remove((mUpnpList*)node);
        mupnp_http_persistentconnection_delete(node);
        iterate = true;
        break;
      }
    }
  } while (iterate);

  /* Get persistent node */
  for (node = (mUpnpHttpPersistentConnection*)mupnp_list_gets((mUpnpList*)cache);
       node != NULL;
       node = (mUpnpHttpPersistentConnection*)mupnp_list_next((mUpnpList*)node)) {
    if (mupnp_strcmp(mupnp_string_getvalue(node->host), host) == 0 && node->port == port) {
      /* Node was required, remove and add again to refresh cache */
      mupnp_list_remove((mUpnpList*)node);
      mupnp_list_add((mUpnpList*)cache, (mUpnpList*)node);

      node->timestamp = mupnp_getcurrentsystemtime();

      mupnp_log_debug_s("Persistent HTTP Connection cache HIT for %s:%d\n", host, port);

      return node->cacheData;
    }
  }

  mupnp_log_debug_s("Persistent HTTP Connection cache MISS for %s:%d\n", host, port);

  mupnp_log_debug_l4("Leaving...\n");

  return NULL;
}

static mUpnpHttpPersistentConnection* mupnp_http_persistentconnection_find(const char* host, int port)
{
  for (mUpnpHttpPersistentConnection* entry = (mUpnpHttpPersistentConnection*)mupnp_list_gets((mUpnpList*)cache);
       entry != NULL;
       entry = (mUpnpHttpPersistentConnection*)mupnp_list_next((mUpnpList*)entry)) {
    if (entry->port == port && mupnp_strcmp(mupnp_string_getvalue(entry->host), host) == 0)
      return entry;
  }
  return NULL;
}

static void mupnp_http_persistentconnection_evict_oldest_if_full(void)
{
  if (mupnp_list_size((mUpnpList*)cache) < MUPNP_HTTP_PERSISTENT_CACHE_SIZE)
    return;

  mUpnpHttpPersistentConnection* oldest = (mUpnpHttpPersistentConnection*)mupnp_list_next((mUpnpList*)cache);
  mupnp_list_remove((mUpnpList*)oldest);
  mupnp_http_persistentconnection_delete(oldest);
  mupnp_log_debug_s("Max persistent HTTP connection cache reached.\n");
}

static mUpnpHttpPersistentConnection* mupnp_http_persistentconnection_new_for_host(const char* host, int port)
{
  mUpnpHttpPersistentConnection* entry = mupnp_http_persistentconnection_new();
  if (!entry)
    return NULL;
  if (!mupnp_string_addvalue(entry->host, host)) {
    mupnp_http_persistentconnection_delete(entry);
    return NULL;
  }
  mupnp_log_debug_s("Adding persistent HTTP Connection %s:%d to cache\n", host, port);
  mupnp_log_debug_s("Persistent connections: %d\n", mupnp_list_size((mUpnpList*)cache));
  return entry;
}

/****************************************
 * mupnp_http_persistentconnection_put
 ****************************************/

bool mupnp_http_persistentconnection_put(char* host, int port, void* data)
{
  mupnp_log_debug_l4("Entering...\n");

  if (!mupnp_list_header_is_ready((mUpnpList*)cache)) {
    mupnp_log_debug("(put) No initialized persistent connection cache.\n");
    return false;
  }
  if (!host || !*host)
    return false;

  mUpnpHttpPersistentConnection* entry = mupnp_http_persistentconnection_find(host, port);
  if (entry) {
    if (entry->cacheData == data) {
      entry->timestamp = mupnp_getcurrentsystemtime();
      return true;
    }
    mupnp_log_debug_s("Found cached persistent connection for %s:%d\n", mupnp_string_getvalue(entry->host), entry->port);
    mupnp_list_remove((mUpnpList*)entry);
  } else {
    mupnp_http_persistentconnection_evict_oldest_if_full();
    if (!data)
      return true;

    entry = mupnp_http_persistentconnection_new_for_host(host, port);
    if (!entry)
      return false;
  }

  if (data) {
    entry->port = port;
    entry->timestamp = mupnp_getcurrentsystemtime();
    if (!mupnp_list_append_detached((mUpnpList*)cache, (mUpnpList*)entry)) {
      mupnp_http_persistentconnection_delete(entry);
      return false;
    }
    /* The caller retains data on failure; the cache owns it from here. */
    void* oldData = entry->cacheData;
    entry->cacheData = data;
    mupnp_http_persistentconnection_delete_data(oldData);
  } else {
    mupnp_http_persistentconnection_delete(entry);
  }

  mupnp_log_debug_l4("Leaving...\n");
  return true;
}

/****************************************
 * mupnp_http_persistentconnection_clear
 ****************************************/

void mupnp_http_persistentconnection_clear(void)
{
  mupnp_log_debug_l4("Entering...\n");

  /* If we dont have cache, then just exit */
  if (cache == NULL)
    return;

  mupnp_http_persistentconnection_lock();
  mupnp_list_clear((mUpnpList*)cache, (MUPNP_LIST_DESTRUCTORFUNC)mupnp_http_persistentconnection_delete);
  free(cache);
  cache = NULL;
  mupnp_http_persistentconnection_unlock();

  mupnp_mutex_delete(persistentConnectionMutex);
  persistentConnectionMutex = NULL;

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_http_persistentconnection_lock
 ****************************************/

void mupnp_http_persistentconnection_lock(void)
{
  mupnp_log_debug_l4("Entering...\n");

  if (persistentConnectionMutex == NULL)
    return;

  mupnp_mutex_lock(persistentConnectionMutex);

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_http_persistentconnection_unlock
 ****************************************/

void mupnp_http_persistentconnection_unlock(void)
{
  mupnp_log_debug_l4("Entering...\n");

  if (persistentConnectionMutex == NULL)
    return;

  mupnp_mutex_unlock(persistentConnectionMutex);

  mupnp_log_debug_l4("Leaving...\n");
}
