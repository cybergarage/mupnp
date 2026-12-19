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

#include <mupnp/control/control.h>
#include <mupnp/controlpoint.h>
#include <mupnp/net/uri.h>
#include <mupnp/upnp_limit.h>
#include <mupnp/util/log.h>

#include "ssdp/diagnostics_internal.h"

/****************************************
 * MUPNP_NOUSE_CONTROLPOINT (Begin)
 ****************************************/

#if !defined(MUPNP_NOUSE_CONTROLPOINT)

/****************************************
 * static function defines
 ****************************************/

#if defined(MUPNP_USE_STDDCP)
char* mupnp_service_getstddcp(mUpnpService* service);
bool mupnp_service_hasstddcp(mUpnpService* service);
#endif

/****************************************
 * static function defines
 ****************************************/

static void mupnp_controlpoint_ssdplistner(mUpnpSSDPPacket* ssdpPkt);
static void mupnp_controlpoint_ssdpresponselistner(mUpnpSSDPPacket* ssdpPkt);

/**
 * Get the event subscription callback URI
 *
 * @param ctrlPoint The control point in question
 * @param ifaddr Interface address
 * @param buf Buffer used to store callback url
 * @param bufLen Buffer length
 *
 * @return Event callback url (pointer to buf)
 */

const char* mupnp_controlpoint_geteventsubcallbackurl(mUpnpControlPoint* ctrlPoint, char* ifaddr, char* buf, size_t bufLen)
{
  mupnp_log_debug_l4("Entering...\n");

  /**** Thanks for Theo Beisch (2005/08/25) ****/
  return mupnp_net_getmodifierhosturl(ifaddr, mupnp_controlpoint_geteventport(ctrlPoint), mupnp_controlpoint_geteventsuburi(ctrlPoint), "<", ">", buf, bufLen);

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************************************************
 * Control Point top-level control
 ****************************************************************************/

typedef struct _mUpnpControlPointFetch {
  struct _mUpnpControlPointFetch* next;
  char udn[MUPNP_UDN_LEN_MAX];
  char rootUdn[MUPNP_UDN_LEN_MAX];
  const char* location;
  const char* source;
  bool superseded;
} mUpnpControlPointFetch;

typedef struct {
  uint64_t scope;
  uint64_t scan;
  uint64_t candidate;
  const char* origin;
} mUpnpDiscoveryTrace;

typedef struct _mUpnpDiscoveryWork {
  struct _mUpnpDiscoveryWork* next;
  mUpnpSSDPPacket* packet;
  mUpnpDiscoveryTrace trace;
  unsigned long epoch;
  char udn[MUPNP_UDN_LEN_MAX];
  char rootUdn[MUPNP_UDN_LEN_MAX];
  bool superseded;
  bool ready;
  bool detached;
  bool refreshOnly;
} mUpnpDiscoveryWork;

/* These backends already support cooperative cancellation of native socket
 * waits. The existing libcurl path holds its global cache lock during I/O. */
#if !defined(WIN32) && !defined(BTRON) && !defined(ITRON) && !defined(TENGINE) \
    && !defined(ESP_PLATFORM) && !defined(MUPNP_HTTP_CURL)
#define MUPNP_ASYNC_SSDP_FETCH
#endif

#define MUPNP_DISCOVERY_WORKERS 2
#define MUPNP_DISCOVERY_QUEUE_LIMIT 32

typedef struct {
  mUpnpControlPoint* ctrlPoint;
  mUpnpThread* thread;
  mUpnpCond* wake;
  mUpnpDiscoveryWork* active;
} mUpnpDiscoveryWorker;

typedef struct _mUpnpControlPointWorkQueue {
  mUpnpDiscoveryWorker workers[MUPNP_DISCOVERY_WORKERS];
  mUpnpDiscoveryWork* first;
  unsigned count;
} mUpnpControlPointWorkQueue;

bool mupnp_controlpoint_startdiscoveryworkers(mUpnpControlPoint* ctrlPoint);
static void mupnp_controlpoint_stopdiscoveryworkers(mUpnpControlPoint* ctrlPoint);
void mupnp_controlpoint_acceptssdp(mUpnpControlPoint* ctrlPoint, mUpnpSSDPPacket* packet, bool response);


/**
 * Create a new control point. Does not start any threads.
 *
 * @return A newly-created mUpnpControlPoint
 */
mUpnpControlPoint* mupnp_controlpoint_new(void)
{
  mUpnpControlPoint* ctrlPoint;

  mupnp_log_debug_l4("Entering...\n");

  ctrlPoint = (mUpnpControlPoint*)malloc(sizeof(mUpnpControlPoint));

  if (NULL != ctrlPoint) {
#ifdef MUPNP_HTTP_USE_PERSISTENT_CONNECTIONS
    mupnp_http_persistentconnection_init();
#endif
    ctrlPoint->mutex = mupnp_mutex_new();
    ctrlPoint->pendingFetches = NULL;
    ctrlPoint->discoveryWorkQueue = NULL;
    ctrlPoint->fetchCond = mupnp_cond_new();
    ctrlPoint->discoveryEpoch = 0;
    ctrlPoint->diagnosticScope = mupnp_log_next_diagnostic_id();
    ctrlPoint->diagnosticScan = 0;
    ctrlPoint->diagnosticListenerWorkers = 0;
    ctrlPoint->diagnosticListenerState = MUPNP_SSDP_LISTENER_NOT_STARTED;
    ctrlPoint->diagnosticSearchCalls = 0;
    ctrlPoint->diagnosticSearchesInFlight = 0;
    ctrlPoint->diagnosticSendsAttempted = 0;
    ctrlPoint->diagnosticSendsSucceeded = 0;
    ctrlPoint->diagnosticSendsFailed = 0;
    ctrlPoint->diagnosticResponsesObserved = 0;
    ctrlPoint->retainDeviceOnSCPDFailure = false;
    ctrlPoint->stopping = false;
    ctrlPoint->deviceRootNodeList = mupnp_xml_nodelist_new();
    ctrlPoint->deviceList = mupnp_devicelist_new();
    ctrlPoint->ssdpServerList = mupnp_ssdp_serverlist_new();
    ctrlPoint->ssdpResServerList = mupnp_ssdpresponse_serverlist_new();
    ctrlPoint->httpServerList = mupnp_http_serverlist_new();
    ctrlPoint->httpEventURI = mupnp_string_new();
    ctrlPoint->eventListeners = mupnp_eventlistenerlist_new();

    /* Expiration handling */
    ctrlPoint->expThread = mupnp_thread_new();
    mupnp_thread_setaction(ctrlPoint->expThread, mupnp_controlpoint_expirationhandler);
    mupnp_thread_setuserdata(ctrlPoint->expThread, ctrlPoint);
    ctrlPoint->expMutex = mupnp_mutex_new();
    ctrlPoint->expCond = mupnp_cond_new();

    ctrlPoint->ifCache = mupnp_net_interfacelist_new();

    mupnp_controlpoint_setssdplistener(ctrlPoint, NULL);
    mupnp_controlpoint_setssdpresponselistener(ctrlPoint, NULL);
    mupnp_controlpoint_sethttplistener(ctrlPoint, NULL);
    mupnp_controlpoint_setdevicelistener(ctrlPoint, NULL);

    mupnp_controlpoint_setssdpresponseport(ctrlPoint, MUPNP_CONTROLPOINT_SSDP_RESPONSE_DEFAULT_PORT);
    mupnp_controlpoint_setssdpsearchmx(ctrlPoint, MUPNP_CONTROLPOINT_SSDP_DEFAULT_SEARCH_MX);
    mupnp_controlpoint_seteventport(ctrlPoint, MUPNP_CONTROLPOINT_HTTP_EVENT_DEFAULT_PORT);
    mupnp_controlpoint_seteventsuburi(ctrlPoint, MUPNP_CONTROLPOINT_HTTP_EVENTSUB_URI);

    mupnp_controlpoint_setuserdata(ctrlPoint, NULL);
  }

  mupnp_log_debug_l4("Leaving...\n");

  return ctrlPoint;
}

/**
 * Destroy the given control point
 *
 * @param ctrlPoint The control point struct to destroy
 */
void mupnp_controlpoint_delete(mUpnpControlPoint* ctrlPoint)
{
  mupnp_log_debug_l4("Entering...\n");

  mupnp_controlpoint_stop(ctrlPoint);

  /* Delete cached interfaces */
  mupnp_net_interfacelist_delete(ctrlPoint->ifCache);

  /* Delete expiration handlers */
  mupnp_thread_delete(ctrlPoint->expThread);
  mupnp_mutex_delete(ctrlPoint->expMutex);
  mupnp_cond_delete(ctrlPoint->expCond);

  /* Delete others */
  mupnp_cond_delete(ctrlPoint->fetchCond);
  mupnp_mutex_delete(ctrlPoint->mutex);
  mupnp_xml_nodelist_delete(ctrlPoint->deviceRootNodeList);
  mupnp_devicelist_delete(ctrlPoint->deviceList);
  mupnp_ssdp_serverlist_delete(ctrlPoint->ssdpServerList);
  mupnp_ssdpresponse_serverlist_delete(ctrlPoint->ssdpResServerList);
  mupnp_http_serverlist_delete(ctrlPoint->httpServerList);
  mupnp_string_delete(ctrlPoint->httpEventURI);
  mupnp_eventlistenerlist_delete(ctrlPoint->eventListeners);

#ifdef MUPNP_HTTP_USE_PERSISTENT_CONNECTIONS
  mupnp_http_persistentconnection_clear();
#endif
  free(ctrlPoint);

  mupnp_log_debug_l4("Leaving...\n");
}

/**
 * Activate the control point. Starts listening for SSDP messages etc.
 * You must call this function before you can actually use a control point.
 *
 * @param ctrlPoint The control point to start
 *
 * @return true if successful; otherwise false
 *
 */
static void mupnp_controlpoint_observe_ssdp(void* context, int event)
{
  mUpnpControlPoint* ctrlPoint = context;
  if (!ctrlPoint)
    return;
  mupnp_controlpoint_lock(ctrlPoint);
  if (event == MUPNP_SSDP_DIAGNOSTIC_READY && !ctrlPoint->stopping) {
    ++ctrlPoint->diagnosticListenerWorkers;
  } else if (event == MUPNP_SSDP_DIAGNOSTIC_EXIT && ctrlPoint->diagnosticListenerWorkers) {
    --ctrlPoint->diagnosticListenerWorkers;
    if (!ctrlPoint->diagnosticListenerWorkers && !ctrlPoint->stopping)
      ctrlPoint->diagnosticListenerState = MUPNP_SSDP_LISTENER_FAILED;
  } else if (event == MUPNP_SSDP_DIAGNOSTIC_START_FAILURE && !ctrlPoint->stopping
      && !ctrlPoint->diagnosticListenerWorkers) {
    ctrlPoint->diagnosticListenerState = MUPNP_SSDP_LISTENER_FAILED;
  } else if (event == MUPNP_SSDP_DIAGNOSTIC_DATAGRAM && ctrlPoint->diagnosticScan && !ctrlPoint->stopping) {
    mupnp_ssdp_diagnostic_add(&ctrlPoint->diagnosticResponsesObserved, 1);
  }
  mupnp_controlpoint_unlock(ctrlPoint);
}

static bool mupnp_controlpoint_start_core(mUpnpControlPoint* ctrlPoint)
{
  mUpnpHttpServerList* httpServerList;
  MUPNP_HTTP_LISTENER httpListener;
  int httpEventPort;
  mUpnpSSDPServerList* ssdpServerList;
  mUpnpSSDPResponseServerList* ssdpResServerList;
  int ssdpResPort;
  int ssdpMaxResPort;
#if defined(ESP_PLATFORM)
  int httpAttempts = 0;
#endif

  mupnp_log_debug_l4("Entering...\n");

  mupnp_controlpoint_stop(ctrlPoint);
  mupnp_controlpoint_lock(ctrlPoint);
  ctrlPoint->stopping = false;
  ctrlPoint->diagnosticListenerState = MUPNP_SSDP_LISTENER_UNKNOWN;
  mupnp_controlpoint_unlock(ctrlPoint);

  (void)mupnp_controlpoint_startdiscoveryworkers(ctrlPoint);

  /* Expiration handling */
#if defined(ESP_PLATFORM)
  if (!mupnp_thread_start(ctrlPoint->expThread))
    return false;
#else
  mupnp_thread_start(ctrlPoint->expThread);
#endif

  /**** Cache current interfaces ****/
  mupnp_net_gethostinterfaces(ctrlPoint->ifCache);
  /* Retrying HTTP ports cannot help when there is no usable interface. */
  if (mupnp_net_interfacelist_size(ctrlPoint->ifCache) == 0) {
    mupnp_controlpoint_stop(ctrlPoint);
    return false;
  }

  /**** HTTP Server ****/
  httpEventPort = mupnp_controlpoint_geteventport(ctrlPoint);
  httpServerList = mupnp_controlpoint_gethttpserverlist(ctrlPoint);
  /* Opening HTTP server may fail, so try many ports */
  while (mupnp_http_serverlist_open(httpServerList, httpEventPort) == false) {
#if defined(ESP_PLATFORM)
    if (++httpAttempts >= 10 || httpEventPort >= 65535)
      goto startup_failed;
#endif
    mupnp_controlpoint_seteventport(ctrlPoint, httpEventPort + 1);
    httpEventPort = mupnp_controlpoint_geteventport(ctrlPoint);
  }
  mupnp_http_serverlist_setuserdata(httpServerList, ctrlPoint);
  httpListener = mupnp_controlpoint_gethttplistener(ctrlPoint);
  if (httpListener == NULL)
    httpListener = mupnp_controlpoint_httprequestreceived;
  mupnp_http_serverlist_setlistener(httpServerList, httpListener);
#if defined(ESP_PLATFORM)
  if (!mupnp_http_serverlist_start(httpServerList))
    goto startup_failed;
#else
  mupnp_http_serverlist_start(httpServerList);
#endif

  /**** SSDP Server ****/
  ssdpServerList = mupnp_controlpoint_getssdpserverlist(ctrlPoint);
  if (mupnp_ssdp_serverlist_open(ssdpServerList) == false)
#if defined(ESP_PLATFORM)
    goto startup_failed;
#else
    return false;
#endif
  mupnp_ssdp_serverlist_setlistener(ssdpServerList, mupnp_controlpoint_ssdplistner);
  mupnp_ssdp_serverlist_setuserdata(ssdpServerList, ctrlPoint);
  if (mupnp_ssdp_serverlist_start(ssdpServerList) == false)
#if defined(ESP_PLATFORM)
    goto startup_failed;
#else
    return false;
#endif

  /**** SSDP Response Server ****/
  ssdpResPort = mupnp_controlpoint_getssdpresponseport(ctrlPoint);
  /* below is the max SSDP Response port number to assign (rosfran.borges) */
  ssdpMaxResPort = ssdpResPort + MUPNP_CONTROLPOINT_SSDP_RESPONSE_PORT_MAX_TRIES_INDEX;
  ssdpResServerList = mupnp_controlpoint_getssdpresponseserverlist(ctrlPoint);
  /* Opening SSDP response server may fail, so try many ports */
  while (mupnp_ssdpresponse_serverlist_open(ssdpResServerList, ssdpResPort) == false && (ssdpResPort < ssdpMaxResPort)) {
    mupnp_controlpoint_setssdpresponseport(ctrlPoint, ssdpResPort + 1);
    ssdpResPort = mupnp_controlpoint_getssdpresponseport(ctrlPoint);
  }
#if defined(ESP_PLATFORM)
  if (mupnp_ssdpresponse_serverlist_size(ssdpResServerList) == 0)
    goto startup_failed;
#endif
  mupnp_ssdpresponse_serverlist_setlistener(ssdpResServerList, mupnp_controlpoint_ssdpresponselistner);
  mupnp_ssdpresponse_serverlist_setuserdata(ssdpResServerList, ctrlPoint);
  for (mUpnpSSDPResponseServer* server = mupnp_ssdpresponse_serverlist_gets(ssdpResServerList);
       server; server = mupnp_ssdpresponse_server_next(server))
    server->diagnosticObserver = mupnp_controlpoint_observe_ssdp;
  unsigned launched = 0;
  bool started = mupnp_ssdpresponse_serverlist_start_observed(ssdpResServerList, &launched);
  if (!launched) {
    mupnp_controlpoint_lock(ctrlPoint);
    ctrlPoint->diagnosticListenerState = MUPNP_SSDP_LISTENER_FAILED;
    mupnp_controlpoint_unlock(ctrlPoint);
  }
  if (!started)
#if defined(ESP_PLATFORM)
    goto startup_failed;
#else
    return false;
#endif

  mupnp_log_debug_l4("Leaving...\n");

  return true;
#if defined(ESP_PLATFORM)
startup_failed:
  mupnp_controlpoint_stop(ctrlPoint);
  return false;
#endif
}

/**
 * Stop the control point. Stops sending/receiveing/responding to any messages.
 *
 * @param ctrlPoint The control point to stop
 *
 * @return true if successful; otherwise false
 *
 */
bool mupnp_controlpoint_start(mUpnpControlPoint* ctrlPoint)
{
  bool started = mupnp_controlpoint_start_core(ctrlPoint);
  if (!started) {
    mupnp_controlpoint_lock(ctrlPoint);
    ctrlPoint->diagnosticListenerState = MUPNP_SSDP_LISTENER_FAILED;
    mupnp_controlpoint_unlock(ctrlPoint);
    mupnp_controlpoint_stopdiscoveryworkers(ctrlPoint);
  }
  return started;
}

bool mupnp_controlpoint_stop(mUpnpControlPoint* ctrlPoint)
{
  mUpnpDevice* dev = NULL;
  mUpnpSSDPServerList* ssdpServerList;
  mUpnpSSDPResponseServerList* ssdpResServerList;
  mUpnpHttpServerList* httpServerList;
  const char* udn = NULL;
  MUPNP_DEVICE_LISTENER listener = mupnp_controlpoint_getdevicelistener(ctrlPoint);

  mupnp_log_debug_l4("Entering...\n");

  /* Reject new work and invalidate unpublished descriptions before joining
     the SSDP workers. Their existing cooperative stop cancels socket waits. */
  mupnp_controlpoint_lock(ctrlPoint);
  ctrlPoint->stopping = true;
  ctrlPoint->diagnosticListenerState = MUPNP_SSDP_LISTENER_NOT_STARTED;
  ctrlPoint->diagnosticListenerWorkers = 0;
  ctrlPoint->discoveryEpoch++;
  mupnp_controlpoint_unlock(ctrlPoint);
  mupnp_controlpoint_stopdiscoveryworkers(ctrlPoint);

  /* Stop expiration handling */
  mupnp_thread_stop_with_cond(ctrlPoint->expThread, ctrlPoint->expCond);
  mupnp_log_debug_s("Expiration thread stopped.\n");

  /**** SSDP Server ****/
  ssdpServerList = mupnp_controlpoint_getssdpserverlist(ctrlPoint);
  mupnp_log_debug_s("Stopping ssdp servers.\n");
  mupnp_ssdp_serverlist_setlistener(ssdpServerList, NULL);
  mupnp_ssdp_serverlist_setuserdata(ssdpServerList, NULL);
  mupnp_ssdp_serverlist_stop(ssdpServerList);
  mupnp_log_debug_s("Done\n");
  mupnp_ssdp_serverlist_close(ssdpServerList);
  mupnp_ssdp_serverlist_clear(ssdpServerList);

  /**** SSDP Response Server ****/
  ssdpResServerList = mupnp_controlpoint_getssdpresponseserverlist(ctrlPoint);
  mupnp_log_debug_s("Stopping ssdp response servers.\n");
  mupnp_ssdpresponse_serverlist_setlistener(ssdpResServerList, NULL);
  mupnp_ssdpresponse_serverlist_setuserdata(ssdpResServerList, NULL);
  mupnp_ssdpresponse_serverlist_stop(ssdpResServerList);
  mupnp_log_debug_s("Done\n");
  mupnp_ssdpresponse_serverlist_close(ssdpResServerList);
  mupnp_ssdpresponse_serverlist_clear(ssdpResServerList);

  /**** HTTP Server ****/
  httpServerList = mupnp_controlpoint_gethttpserverlist(ctrlPoint);
  mupnp_log_debug_s("Stopping http servers.\n");
  mupnp_http_serverlist_setlistener(httpServerList, NULL);
  mupnp_http_serverlist_stop(httpServerList);
  mupnp_log_debug_s("Done\n");
  mupnp_http_serverlist_close(httpServerList);
  mupnp_http_serverlist_clear(httpServerList);

  mupnp_controlpoint_lock(ctrlPoint);

  /* Also join synchronous callers which are not SDK SSDP worker threads. */
  while (ctrlPoint->pendingFetches != NULL)
    mupnp_cond_wait(ctrlPoint->fetchCond, ctrlPoint->mutex, 0);

  mupnp_log_debug_s("Got controlpoint lock.\n");

  /* Unsubscribe from all services */

  for (dev = mupnp_controlpoint_getdevices(ctrlPoint);
       dev != NULL;
       dev = mupnp_device_next(dev)) {
    udn = mupnp_device_getudn(dev);

    /* Call device listener for each device */
    if (udn != NULL && listener != NULL) {
      mupnp_controlpoint_unlock(ctrlPoint);
      listener(ctrlPoint, udn, mUpnpDeviceStatusRemoved);
      mupnp_controlpoint_lock(ctrlPoint);
    }
  }
  /* Empty device cache */
  mupnp_devicelist_clear(ctrlPoint->deviceList);
  mupnp_log_debug_s("Device list cleared.\n");

  mupnp_controlpoint_unlock(ctrlPoint);

  mupnp_log_debug_l4("Leaving...\n");

  return true;
}

/**
 * Check if  the control point is activated.
 *
 * @param ctrlPoint The control point to stop
 *
 * @return true if running; otherwise false
 *
 */
bool mupnp_controlpoint_isrunning(mUpnpControlPoint* ctrlPoint);
/**
 * Check if  the control point is activated.
 *
 * @param ctrlPoint The control point to stop
 *
 * @return true if running; otherwise false
 *
 */
bool mupnp_controlpoint_isrunning(mUpnpControlPoint* ctrlPoint)
{
  mUpnpHttpServerList* httpServerList;

  httpServerList = mupnp_controlpoint_gethttpserverlist(ctrlPoint);
  if (mupnp_http_serverlist_size(httpServerList) == 0)
    return false;

  return true;
}

/****************************************************************************
 * Control Point locking
 ****************************************************************************/
/**
 * Lock the control point's mutex.
 * The control point should be ALWAYS locked, when a mUpnpDevice*,
 * mUpnpService*, mUpnpAction* or other pointer has been taken into use from
 * the stack. This effectively prevents devices/services from being updated/
 * removed or added while the control point is locked. You should release the
 * lock as soon as possible with @ref mupnp_controlpoint_unlock
 *
 * @note Do NOT save any mUpnp* pointers to user-space variables. Use them
 * only as local variables (inside one function) after gaining a mutex lock.
 * Release the lock as soon as you are done accessing the pointer, and then
 * discard the pointer immediately.
 *
 * @param ctrlPoint The control point in question
 */
#ifndef WITH_THREAD_LOCK_TRACE
bool mupnp_controlpoint_lock(mUpnpControlPoint* ctrlPoint)
{
  mupnp_log_debug_l4("Entering...\n");

  return mupnp_mutex_lock(ctrlPoint->mutex);

  mupnp_log_debug_l4("Leaving...\n");
}

/**
 * Release a previously locked control point mutex.
 * See @ref mupnp_controlpoint_lock for a more detailed description on
 * the control point locking mechanism.
 *
 * @param ctrlPoint The control point in question
 */
bool mupnp_controlpoint_unlock(mUpnpControlPoint* ctrlPoint)
{
  mupnp_log_debug_l4("Entering...\n");

  return mupnp_mutex_unlock(ctrlPoint->mutex);

  mupnp_log_debug_l4("Leaving...\n");
}
#endif
/****************************************************************************
 * Device searching
 ****************************************************************************/

/**
 * Find a device from the control point by the exact type of the device.
 * This function searches for devices, whose *complete type string*
 * matches the given string, including version number. For example:
 * "urn:schemas-upnp-org:device:FooDevice:1". If you need to disregard
 * the version, use \ref mupnp_controlpoint_getdevicebytype
 *
 * \param ctrlPoint Controlpoint in question
 * \param exacttype Type of the device
 *
 */
mUpnpDevice* mupnp_controlpoint_getdevicebyexacttype(mUpnpControlPoint* ctrlPoint, const char* exacttype)
{
  mUpnpDevice* dev = NULL;
  mUpnpDevice* childDev = NULL;

  mupnp_log_debug_l4("Entering...\n");

  if (mupnp_strlen(exacttype) <= 0 || ctrlPoint == NULL) {
    return NULL;
  }

  for (dev = mupnp_controlpoint_getdevices(ctrlPoint);
       dev != NULL;
       dev = mupnp_device_next(dev)) {
    if (mupnp_strcmp(mupnp_device_getdevicetype(dev),
            exacttype)
        == 0) {
      return dev;
    }

    childDev = mupnp_device_getdevicebyexacttype(dev, exacttype);
    if (childDev != NULL) {
      return childDev;
    }
  }

  mupnp_log_debug_l4("Leaving...\n");

  return NULL;
}

/**
 * Find a device from the controlpoint by the type of the device.
 * This function searches for devices, whose *type part* (i.e. not including
 * the version) of the device type string matches the given string.
 * For example: "urn:schemas-upnp-org:device:FooDevice". If you need
 * to know the version of a device, use \ref mupnp_devicetype_getversion
 *
 * \param ctrlPoint Controlpoint in question
 * \param type Type of the device
 *
 */
mUpnpDevice* mupnp_controlpoint_getdevicebytype(mUpnpControlPoint* ctrlPoint, const char* type)
{
  mUpnpDevice* dev = NULL;
  mUpnpDevice* childDev = NULL;
  const char* typeString = NULL;
  char* part = NULL;

  mupnp_log_debug_l4("Entering...\n");

  if (mupnp_strlen(type) <= 0 || ctrlPoint == NULL) {
    return NULL;
  }

  for (dev = mupnp_controlpoint_getdevices(ctrlPoint);
       dev != NULL;
       dev = mupnp_device_next(dev)) {
    typeString = mupnp_device_getdevicetype(dev);
    if (typeString != NULL) {
      part = mupnp_devicetype_getschematype(typeString);
      if (mupnp_strcmp(part, type) == 0) {
        free(part);

        return dev;
      }
      else {
        free(part);
      }
    }

    childDev = mupnp_device_getdevicebytype(dev, type);
    if (childDev != NULL) {
      return childDev;
    }
  }

  mupnp_log_debug_l4("Leaving...\n");

  return NULL;
}

/**
 * Find a device from the controlpoint by the UDN of the device.
 *
 * \param ctrlPoint Controlpoint in question
 * \param udn Type of the device
 *
 */
mUpnpDevice* mupnp_controlpoint_getdevicebyudn(mUpnpControlPoint* ctrlPoint, const char* udn)
{
  mUpnpDevice* dev = NULL;
  mUpnpDevice* childDev = NULL;

  mupnp_log_debug_l4("Entering...\n");

  if (mupnp_strlen(udn) <= 0 || ctrlPoint == NULL) {
    return NULL;
  }

  for (dev = mupnp_controlpoint_getdevices(ctrlPoint);
       dev != NULL;
       dev = mupnp_device_next(dev)) {
    if (mupnp_strcmp(mupnp_device_getudn(dev), udn) == 0) {
      return dev;
    }
    childDev = mupnp_device_getdevicebyudn(dev, udn);
    if (childDev != NULL) {
      return childDev;
    }
  }

  mupnp_log_debug_l4("Leaving...\n");

  return NULL;
}

/****************************************************************************
 * Service SCPD
 ****************************************************************************/

/**
 * Parse the service description from the service's SCPD URL. Do not call
 * this from user applications.
 *
 * @param service The service in question
 * @return true if successful; otherwise false
 */
static bool mupnp_controlpoint_readservicescpd(mUpnpService* service, bool allowBundledFallback)
{
  (void)allowBundledFallback;
  mUpnpNetURL* scpdURL;
  bool scpdParseSuccess;

  mupnp_log_debug_l4("Entering...\n");

  scpdURL = mupnp_service_getscpdurl(service);

  if (NULL == scpdURL)
    return mupnp_service_parsedescriptionurl(service, NULL);

  mupnp_log_debug_s("SCPD URL: %s\n", mupnp_net_url_getrequest(scpdURL));
  scpdParseSuccess = mupnp_service_parsedescriptionurl(service, scpdURL);

  mupnp_net_url_delete(scpdURL);
  if (scpdParseSuccess == true)
    return true;

#if defined(MUPNP_USE_STDDCP)
  if (allowBundledFallback && mupnp_service_hasstddcp(service)) {
    char* stdDCP = mupnp_service_getstddcp(service);
    scpdParseSuccess = mupnp_service_parsedescription(service, stdDCP, mupnp_strlen(stdDCP));
  }
#endif

  mupnp_log_debug_l4("Leaving...\n");

  return scpdParseSuccess;
}

/****************************************
 * mupnp_controlpoint_parseservicesfordevice
 ****************************************/

bool mupnp_controlpoint_parsescservicescpd(mUpnpService* service)
{
  return mupnp_controlpoint_readservicescpd(service, true);
}

static bool mupnp_controlpoint_loaddevicescpds(mUpnpDevice* dev, bool retainPartial)
{
  mUpnpService* service;
  mUpnpDevice* childDev;

  mupnp_log_debug_l4("Entering...\n");

  for (service = mupnp_device_getservices(dev); service != NULL; service = mupnp_service_next(service)) {
    if (!mupnp_controlpoint_readservicescpd(service, !retainPartial)) {
      if (!retainPartial)
        return false;
      /* This is an unpublished candidate, never a shared/active service. */
      mupnp_service_clear(service);
    }
  }

  /* Now only root SCPDs for root services are parsed, but also child
           devices' services have to be parsed, so parse them */
  for (childDev = mupnp_device_getdevices(dev); childDev != NULL; childDev = mupnp_device_next(childDev)) {
    if (!mupnp_controlpoint_loaddevicescpds(childDev, retainPartial)) {
      return false;
    }
  }

  mupnp_log_debug_l4("Leaving...\n");

  return true;
}

bool mupnp_controlpoint_parseservicesfordevice(mUpnpDevice* dev, mUpnpSSDPPacket* ssdpPkt)
{
  (void)ssdpPkt;
  return mupnp_controlpoint_loaddevicescpds(dev, false);
}

void mupnp_controlpoint_setretaindeviceonscpdfailure(mUpnpControlPoint* ctrlPoint, bool retain)
{
  mupnp_controlpoint_lock(ctrlPoint);
  ctrlPoint->retainDeviceOnSCPDFailure = retain;
  mupnp_controlpoint_unlock(ctrlPoint);
}

uint64_t mupnp_controlpoint_getdiagnosticscope(const mUpnpControlPoint* ctrlPoint)
{
  return ctrlPoint ? ctrlPoint->diagnosticScope : 0;
}

uint64_t mupnp_controlpoint_begindiagnosticscan(mUpnpControlPoint* ctrlPoint)
{
  if (!ctrlPoint)
    return 0;
  uint64_t scan = mupnp_log_next_diagnostic_id();
  mupnp_controlpoint_lock(ctrlPoint);
  ctrlPoint->diagnosticScan = scan;
  ctrlPoint->diagnosticSearchCalls = 0;
  ctrlPoint->diagnosticSearchesInFlight = 0;
  ctrlPoint->diagnosticSendsAttempted = 0;
  ctrlPoint->diagnosticSendsSucceeded = 0;
  ctrlPoint->diagnosticSendsFailed = 0;
  ctrlPoint->diagnosticResponsesObserved = 0;
  mupnp_controlpoint_unlock(ctrlPoint);
  return scan;
}

void mupnp_controlpoint_enddiagnosticscan(mUpnpControlPoint* ctrlPoint, uint64_t scan)
{
  if (!ctrlPoint || !scan)
    return;
  mupnp_controlpoint_lock(ctrlPoint);
  mUpnpLogSsdpTransportSummary summary = { 0 };
  if (ctrlPoint->diagnosticScan == scan) {
    ctrlPoint->diagnosticScan = 0;
    summary.scope = ctrlPoint->diagnosticScope;
    summary.scan = scan;
    summary.searchCalls = ctrlPoint->diagnosticSearchCalls;
    summary.sendAttempted = ctrlPoint->diagnosticSendsAttempted;
    summary.sendSucceeded = ctrlPoint->diagnosticSendsSucceeded;
    summary.sendFailed = ctrlPoint->diagnosticSendsFailed;
    summary.responsesObserved = ctrlPoint->diagnosticResponsesObserved;
    summary.listenerState = ctrlPoint->diagnosticListenerWorkers ? MUPNP_SSDP_LISTENER_READY :
        (mUpnpLogSsdpListenerState)ctrlPoint->diagnosticListenerState;
#if !defined(BTRON) && !defined(ITRON) && !defined(TENGINE)
    summary.sendAvailable = ctrlPoint->diagnosticSearchesInFlight == 0
        && summary.sendAttempted < MUPNP_SSDP_DIAGNOSTIC_LIMIT;
#endif
  }
  mupnp_controlpoint_unlock(ctrlPoint);
  mupnp_log_ssdp_transport_summary(&summary);
}

static void mupnp_controlpoint_trace(mUpnpDiscoveryTrace id, const char* event, const char* outcome, const char* reason, int status)
{
  if (!id.candidate)
    return;

  const mUpnpLogDiscoveryEvent record = {
    .scope = id.scope,
    .scan = id.scan,
    .candidate = id.candidate,
    .event = event,
    .outcome = outcome,
    .reason = reason,
    .httpStatus = status,
  };
  mupnp_log_discovery_event_with_origin(SEV_INFO, &record, id.origin);
}

#ifndef MUPNP_OPTIMIZED_CP_MODE
static void mupnp_controlpoint_tracescpd(mUpnpDevice* dev, mUpnpDiscoveryTrace ids)
{
  if (!ids.candidate)
    return;
  for (mUpnpService* service = mupnp_device_getservices(dev); service; service = mupnp_service_next(service)) {
    const char* outcome;
    mUpnpScpdFetchResult result = mupnp_service_getscpdfetchresult(service);
    switch (result.outcome) {
    case MUPNP_SCPD_FETCH_UNAVAILABLE_URL: outcome = "unavailable_url"; break;
    case MUPNP_SCPD_FETCH_TRANSPORT_FAILURE: outcome = "transport_failure"; break;
    case MUPNP_SCPD_FETCH_HTTP_FAILURE: outcome = "http_failure"; break;
    case MUPNP_SCPD_FETCH_PARSE_FAILURE: outcome = "parse_failure"; break;
    case MUPNP_SCPD_FETCH_PARSED: outcome = "parsed"; break;
    default: continue;
    }
    mupnp_controlpoint_trace(ids, "service_description", outcome, NULL, result.httpStatus);
  }
  for (mUpnpDevice* child = mupnp_device_getdevices(dev); child; child = mupnp_device_next(child))
    mupnp_controlpoint_tracescpd(child, ids);
}
#endif

static const char* mupnp_controlpoint_description_outcome(bool http, int httpStatus, bool parsed)
{
  if (!http)
    return "unavailable_url";
  if (!httpStatus)
    return "transport_failure";
  if (httpStatus < 200 || httpStatus >= 300)
    return "http_failure";
  return parsed ? "parsed" : "parse_failure";
}

static mUpnpDevice* mupnp_controlpoint_createdevicefromssdkpacket(mUpnpSSDPPacket* ssdpPkt, bool retainPartial, mUpnpDiscoveryTrace ids, const char** failure)
{
#ifdef MUPNP_OPTIMIZED_CP_MODE
  (void)retainPartial;
#endif
  const char* location;
  mUpnpNetURL* url;
  mUpnpDevice* dev;
  bool parseSuccess;

  mupnp_log_debug_l4("Entering...\n");

  location = mupnp_ssdp_packet_getlocation(ssdpPkt);
  if (mupnp_strlen(location) <= 0)
    return NULL;

  dev = mupnp_device_new();

  url = mupnp_net_url_new();
  mupnp_net_url_set(url, location);
  int httpStatus = 0;
  bool http = mupnp_net_url_ishttpprotocol(url);
  parseSuccess = mupnp_device_parsedescriptionurlwithstatus(dev, url, ids.candidate ? &httpStatus : NULL);
  const char* outcome = mupnp_controlpoint_description_outcome(http, httpStatus, parseSuccess);
  mupnp_controlpoint_trace(ids, "device_description", outcome, NULL, httpStatus);
  if (parseSuccess) {
    mupnp_device_sethttpport(dev, mupnp_net_url_getport(url));
  }
  mupnp_net_url_delete(url);

  if (parseSuccess == false) {
    mupnp_device_delete(dev);
    return NULL;
  }

  mupnp_device_setssdppacket(dev, ssdpPkt);

#ifndef MUPNP_OPTIMIZED_CP_MODE
  bool scpdSuccess = mupnp_controlpoint_loaddevicescpds(dev, retainPartial);
  mupnp_controlpoint_tracescpd(dev, ids);
  if (!scpdSuccess) {
    *failure = "scpd_failed";
    mupnp_device_delete(dev);
    return NULL;
  }
#endif

  mupnp_log_debug_l4("Leaving...\n");

  return dev;
}

/****************************************
 * mupnp_controlpoint_adddevicebyssdppacket
 ****************************************/

static void mupnp_controlpoint_fetchdevice(mUpnpControlPoint* ctrlPoint, mUpnpSSDPPacket* ssdpPkt,
    mUpnpDiscoveryTrace ids, const mUpnpDiscoveryWork* work)
{
  mUpnpDevice* dev;
  mUpnpDevice* candidate = NULL;
  mUpnpControlPointFetch fetch;
  mUpnpControlPointFetch* pending;
  mUpnpControlPointFetch** link;
  unsigned long epoch;
  mUpnpString* cachedLocation;
  MUPNP_DEVICE_LISTENER listener;
  mUpnpDeviceStatus status = mUpnpDeviceStatusInvalid;
  bool publish = false;
  const char* terminal = "skipped";
  const char* reason = "description_failed";
  mupnp_usn_getudn(mupnp_ssdp_packet_getusn(ssdpPkt), fetch.udn, sizeof(fetch.udn));
  /* The packet and this reservation belong to the synchronous caller, which
     cannot return until fetching and publication have both finished. */
  fetch.location = mupnp_ssdp_packet_getlocation(ssdpPkt);
  fetch.source = mupnp_ssdp_packet_getremoteaddress(ssdpPkt);
  if (mupnp_strlen(fetch.udn) <= 0 || mupnp_strlen(fetch.location) <= 0) {
    mupnp_controlpoint_trace(ids, "candidate_terminal", "skipped", "incomplete_advertisement", 0);
    return;
  }

  mupnp_controlpoint_lock(ctrlPoint);
  if (ctrlPoint->stopping || (work && (work->superseded || work->epoch != ctrlPoint->discoveryEpoch))) {
    const char* skip = ctrlPoint->stopping ? "stopping" : "superseded";
    mupnp_controlpoint_unlock(ctrlPoint);
    mupnp_controlpoint_trace(ids, "candidate_terminal", "skipped", skip, 0);
    return;
  }
  dev = mupnp_controlpoint_getdevicebyudn(ctrlPoint, fetch.udn);
  if (dev != NULL)
    dev = mupnp_device_getrootdevice(dev);
  if (dev != NULL && mupnp_streq(mupnp_ssdp_packet_getlocation(mupnp_device_getssdppacket(dev)), fetch.location)) {
    /* A plain alive/response refresh needs no description request. */
    mupnp_device_setssdppacket(dev, ssdpPkt);
    status = mUpnpDeviceStatusUpdated;
    mupnp_mutex_lock(ctrlPoint->expMutex);
    mupnp_cond_signal(ctrlPoint->expCond);
    mupnp_mutex_unlock(ctrlPoint->expMutex);
    listener = mupnp_controlpoint_getdevicelistener(ctrlPoint);
    mupnp_controlpoint_unlock(ctrlPoint);
    mupnp_controlpoint_trace(ids, "candidate_terminal", "existing", NULL, 0);
    if (listener != NULL)
      listener(ctrlPoint, fetch.udn, status);
    return;
  }
  if (work && work->refreshOnly) {
    /* A cached-location refresh admitted before a move cannot move the
       registry back once the new description has published. */
    mupnp_controlpoint_unlock(ctrlPoint);
    mupnp_controlpoint_trace(ids, "candidate_terminal", "skipped", "superseded", 0);
    return;
  }
  mupnp_strncpy(fetch.rootUdn, dev != NULL ? mupnp_device_getudn(dev) : fetch.udn, sizeof(fetch.rootUdn));
  fetch.rootUdn[sizeof(fetch.rootUdn) - 1] = '\0';
  fetch.superseded = false;
  for (pending = ctrlPoint->pendingFetches; pending != NULL; pending = pending->next) {
    if (mupnp_streq(pending->location, fetch.location)) {
      mupnp_controlpoint_unlock(ctrlPoint);
      mupnp_controlpoint_trace(ids, "candidate_terminal", "skipped", "duplicate_pending", 0);
      return;
    }
    if (mupnp_streq(pending->udn, fetch.udn) || mupnp_streq(pending->rootUdn, fetch.rootUdn))
      pending->superseded = true;
  }
  cachedLocation = mupnp_string_new();
  if (cachedLocation == NULL) {
    mupnp_controlpoint_unlock(ctrlPoint);
    mupnp_controlpoint_trace(ids, "candidate_terminal", "skipped", "allocation_failed", 0);
    return;
  }
  if (dev != NULL)
    mupnp_string_setvalue(cachedLocation, mupnp_ssdp_packet_getlocation(mupnp_device_getssdppacket(dev)));
  epoch = ctrlPoint->discoveryEpoch;
  bool retainPartial = ctrlPoint->retainDeviceOnSCPDFailure;
  fetch.next = ctrlPoint->pendingFetches;
  ctrlPoint->pendingFetches = &fetch;
  mupnp_controlpoint_unlock(ctrlPoint);

  /* Never retain a borrowed cached device across network I/O. The candidate
     owns its XML, embedded devices, services and copied SSDP data. */
  candidate = mupnp_controlpoint_createdevicefromssdkpacket(ssdpPkt, retainPartial, ids, &reason);
  if (candidate != NULL && !mupnp_streq(mupnp_device_getudn(candidate), fetch.udn)
      && mupnp_device_getdevicebyudn(candidate, fetch.udn) == NULL) {
    reason = "identity_mismatch";
    mupnp_device_delete(candidate);
    candidate = NULL;
  }

  mupnp_controlpoint_lock(ctrlPoint);
  if (!ctrlPoint->stopping && !fetch.superseded && (!work || !work->superseded)
      && epoch == ctrlPoint->discoveryEpoch) {
    publish = true;
    dev = mupnp_controlpoint_getdevicebyudn(ctrlPoint, fetch.udn);
    if (dev != NULL)
      dev = mupnp_device_getrootdevice(dev);
    if (dev != NULL && !mupnp_streq(mupnp_string_getvalue(cachedLocation), mupnp_ssdp_packet_getlocation(mupnp_device_getssdppacket(dev)))) {
      /* Another announcement published this root while HTTP was in flight.
         Do not overwrite the newer cache with an older response. */
      publish = false;
      reason = "superseded";
    }
    else if (dev != NULL) {
      /* Failed alternate LOCATIONs leave the cache and subscriptions intact. */
      if (candidate != NULL) {
        mupnp_device_updatefromdevice(dev, candidate, ssdpPkt);
        terminal = "updated";
        reason = NULL;
      }
      status = mUpnpDeviceStatusUpdated;
    }
    else if (candidate != NULL) {
      /* Embedded advertisements describe a root tree. Recheck the root UDN
         too, so distinct SSDP targets cannot insert duplicate root objects. */
      dev = mupnp_controlpoint_getdevicebyudn(ctrlPoint, mupnp_device_getudn(candidate));
      if (dev == NULL) {
        mupnp_controlpoint_adddevice(ctrlPoint, candidate);
        candidate = NULL;
        status = mUpnpDeviceStatusAdded;
        terminal = "registered";
        reason = NULL;
      }
      else {
        /* The root was added by another target while we fetched. Retain its
           newer description rather than replace it with this response. */
        publish = false;
        reason = "duplicate_root";
      }
    }
  }
  else
    reason = ctrlPoint->stopping ? "stopping" : "superseded";
  mupnp_string_delete(cachedLocation);
  if (candidate != NULL)
    mupnp_device_delete(candidate);
  if (publish && status != mUpnpDeviceStatusInvalid) {
    mupnp_mutex_lock(ctrlPoint->expMutex);
    mupnp_cond_signal(ctrlPoint->expCond);
    mupnp_mutex_unlock(ctrlPoint->expMutex);
  }
  for (link = &ctrlPoint->pendingFetches; *link != NULL; link = &(*link)->next) {
    if (*link == &fetch) {
      *link = fetch.next;
      break;
    }
  }
  mupnp_cond_signal(ctrlPoint->fetchCond);
  listener = mupnp_controlpoint_getdevicelistener(ctrlPoint);
  mupnp_controlpoint_unlock(ctrlPoint);
  mupnp_controlpoint_trace(ids, "candidate_terminal", terminal, reason, 0);
  if (publish && listener != NULL)
    listener(ctrlPoint, fetch.udn, status);
}

static bool mupnp_controlpoint_copy_ssdp_string(mUpnpString* destination, const char* source)
{
  return destination && (!source || !*source || mupnp_string_addvalue(destination, source));
}

/* The receive workers clear/reuse their packet immediately after callbacks. */
static mUpnpSSDPPacket* mupnp_controlpoint_clone_ssdp(mUpnpSSDPPacket* source)
{
  mUpnpSSDPPacket* copy = mupnp_ssdp_packet_new();
  if (!copy)
    return NULL;
  if (!copy->dgmPkt) {
    mupnp_http_headerlist_delete(copy->headerList);
    free(copy->timestamps);
    free(copy);
    return NULL;
  }
  if (!copy->headerList || !copy->timestamps
      || !mupnp_controlpoint_copy_ssdp_string(copy->dgmPkt->data, mupnp_socket_datagram_packet_getdata(source->dgmPkt))
      || !mupnp_controlpoint_copy_ssdp_string(copy->dgmPkt->localAddress, mupnp_ssdp_packet_getlocaladdress(source))
      || !mupnp_controlpoint_copy_ssdp_string(copy->dgmPkt->remoteAddress, mupnp_ssdp_packet_getremoteaddress(source)))
    goto failed;
  mupnp_socket_datagram_packet_setlocalport(copy->dgmPkt, mupnp_socket_datagram_packet_getlocalport(source->dgmPkt));
  mupnp_socket_datagram_packet_setremoteport(copy->dgmPkt, mupnp_socket_datagram_packet_getremoteport(source->dgmPkt));
  for (mUpnpHttpHeader* field = mupnp_ssdp_packet_getheaders(source); field; field = mupnp_http_header_next(field)) {
    mUpnpHttpHeader* owned = mupnp_http_header_new();
    if (!owned)
      goto failed;
    if (!mupnp_controlpoint_copy_ssdp_string(owned->name, mupnp_http_header_getname(field))
        || !mupnp_controlpoint_copy_ssdp_string(owned->value, mupnp_http_header_getvalue(field))) {
      mupnp_http_header_delete(owned);
      goto failed;
    }
    mupnp_ssdp_packet_addheader(copy, owned);
  }
  return copy;

failed:
  mupnp_ssdp_packet_delete(copy);
  return NULL;
}

static mUpnpDiscoveryTrace mupnp_controlpoint_ingress_trace(mUpnpControlPoint* ctrlPoint, const char* origin)
{
  mUpnpDiscoveryTrace trace = {
    .scope = ctrlPoint->diagnosticScope,
    .candidate = mupnp_log_discovery_enabled() ? mupnp_log_next_diagnostic_id() : 0,
    .origin = origin,
  };
  mupnp_controlpoint_lock(ctrlPoint);
  trace.scan = ctrlPoint->diagnosticScan;
  mupnp_controlpoint_unlock(ctrlPoint);
  return trace;
}

static bool mupnp_controlpoint_matching_discovery(const char* udn, const char* root,
    const char* otherUdn, const char* otherRoot)
{
  return mupnp_streq(udn, otherUdn) || mupnp_streq(root, otherRoot)
      || mupnp_streq(udn, otherRoot) || mupnp_streq(root, otherUdn);
}

static void mupnp_controlpoint_wake_discovery(mUpnpControlPointWorkQueue* queue)
{
  for (unsigned i = 0; i < MUPNP_DISCOVERY_WORKERS; ++i)
    if (queue->workers[i].wake)
      mupnp_cond_signal(queue->workers[i].wake);
}

static bool mupnp_controlpoint_same_ssdp_peer(const char* asserted, const char* current)
{
  return !asserted || !*asserted || !current || !*current || mupnp_streq(asserted, current);
}

/* Called with the control-point lock held. Unrelated devices remain valid. */
static void mupnp_controlpoint_invalidate_discovery(mUpnpControlPoint* ctrlPoint,
    const char* udn, const char* root, const char* source)
{
  if (!udn || !*udn)
    return;
  for (mUpnpControlPointFetch* fetch = ctrlPoint->pendingFetches; fetch; fetch = fetch->next)
    if (mupnp_controlpoint_same_ssdp_peer(source, fetch->source)
        && mupnp_controlpoint_matching_discovery(udn, root, fetch->udn, fetch->rootUdn))
      fetch->superseded = true;
  mUpnpControlPointWorkQueue* queue = ctrlPoint->discoveryWorkQueue;
  if (!queue)
    return;
  for (mUpnpDiscoveryWork* work = queue->first; work; work = work->next)
    if (mupnp_controlpoint_same_ssdp_peer(source, mupnp_ssdp_packet_getremoteaddress(work->packet))
        && mupnp_controlpoint_matching_discovery(udn, root, work->udn, work->rootUdn))
      work->superseded = true;
  for (unsigned i = 0; i < MUPNP_DISCOVERY_WORKERS; ++i) {
    mUpnpDiscoveryWork* work = queue->workers[i].active;
    if (work && mupnp_controlpoint_same_ssdp_peer(source, mupnp_ssdp_packet_getremoteaddress(work->packet))
        && mupnp_controlpoint_matching_discovery(udn, root, work->udn, work->rootUdn))
      work->superseded = true;
  }
  mupnp_controlpoint_wake_discovery(queue);
}

static void mupnp_controlpoint_free_work(mUpnpDiscoveryWork* work)
{
  if (work->packet)
    mupnp_ssdp_packet_delete(work->packet);
  free(work);
}

#ifdef MUPNP_ASYNC_SSDP_FETCH
static bool mupnp_controlpoint_same_location(const mUpnpDiscoveryWork* first, const mUpnpDiscoveryWork* second)
{
  return mupnp_streq(mupnp_ssdp_packet_getlocation(first->packet), mupnp_ssdp_packet_getlocation(second->packet));
}

/* Called with the control-point lock held. Preserve ordering for each root,
 * but don't hold unrelated devices behind a slow head item. */
static mUpnpDiscoveryWork** mupnp_controlpoint_next_discovery(mUpnpControlPointWorkQueue* queue)
{
  for (mUpnpDiscoveryWork** item = &queue->first; *item; item = &(*item)->next) {
    mUpnpDiscoveryWork* work = *item;
    if (!work->ready)
      continue;
    if (work->superseded)
      return item;
    bool busy = false;
    for (unsigned i = 0; i < MUPNP_DISCOVERY_WORKERS; ++i) {
      mUpnpDiscoveryWork* active = queue->workers[i].active;
      if (active && (mupnp_controlpoint_same_location(work, active)
          || mupnp_controlpoint_matching_discovery(work->udn, work->rootUdn, active->udn, active->rootUdn))) {
        busy = true;
        break;
      }
    }
    if (!busy)
      return item;
  }
  return NULL;
}

static void mupnp_controlpoint_discovery_worker(mUpnpThread* thread)
{
  mUpnpDiscoveryWorker* worker = mupnp_thread_getuserdata(thread);
  mUpnpControlPoint* ctrlPoint = worker->ctrlPoint;
  while (mupnp_thread_isrunnable(thread)) {
    mupnp_controlpoint_lock(ctrlPoint);
    mUpnpControlPointWorkQueue* queue = ctrlPoint->discoveryWorkQueue;
    mUpnpDiscoveryWork** next = NULL;
    while (!ctrlPoint->stopping && queue && !(next = mupnp_controlpoint_next_discovery(queue))) {
      mupnp_cond_wait(worker->wake, ctrlPoint->mutex, 0);
      queue = ctrlPoint->discoveryWorkQueue;
    }
    if (ctrlPoint->stopping || !next) {
      mupnp_controlpoint_unlock(ctrlPoint);
      return;
    }
    mUpnpDiscoveryWork* work = *next;
    *next = work->next;
    --queue->count;
    worker->active = work;
    mupnp_controlpoint_unlock(ctrlPoint);
    mupnp_controlpoint_fetchdevice(ctrlPoint, work->packet, work->trace, work);
    if (!mupnp_thread_isrunnable(thread)) {
      mupnp_controlpoint_free_work(work);
      return;
    }

    mupnp_controlpoint_lock(ctrlPoint);
    worker->active = NULL;
    if (ctrlPoint->discoveryWorkQueue)
      mupnp_controlpoint_wake_discovery(ctrlPoint->discoveryWorkQueue);
    mupnp_controlpoint_unlock(ctrlPoint);
    mupnp_controlpoint_free_work(work);
  }
}

static bool mupnp_controlpoint_duplicate_work(mUpnpControlPoint* ctrlPoint,
    mUpnpControlPointWorkQueue* queue, mUpnpDiscoveryWork* work)
{
  const char* location = mupnp_ssdp_packet_getlocation(work->packet);
  for (mUpnpControlPointFetch* fetch = ctrlPoint->pendingFetches; fetch; fetch = fetch->next)
    if (!fetch->superseded && mupnp_streq(fetch->location, location))
      return true;
  for (mUpnpDiscoveryWork* item = queue->first; item; item = item->next)
    if (!item->superseded && mupnp_controlpoint_same_location(work, item))
      return true;
  for (unsigned i = 0; i < MUPNP_DISCOVERY_WORKERS; ++i) {
    mUpnpDiscoveryWork* active = queue->workers[i].active;
    if (active && !active->superseded && mupnp_controlpoint_same_location(work, active))
      return true;
  }
  return false;
}

/* The caller owns the receive packet. Only the bounded queue owns a clone. */
static bool mupnp_controlpoint_queue_discovery(mUpnpControlPoint* ctrlPoint,
    mUpnpSSDPPacket* packet, mUpnpDiscoveryTrace trace)
{
  mupnp_controlpoint_lock(ctrlPoint);
  if (!ctrlPoint->discoveryWorkQueue) {
    mupnp_controlpoint_unlock(ctrlPoint);
    return false;
  }
  mupnp_controlpoint_unlock(ctrlPoint);

  mUpnpDiscoveryWork* work = calloc(1, sizeof(*work));
  const char* reason = NULL;
  if (!work) {
    reason = "allocation_failed";
  } else {
    work->trace = trace;
    mupnp_usn_getudn(mupnp_ssdp_packet_getusn(packet), work->udn, sizeof(work->udn));
    if (!*work->udn || !mupnp_strlen(mupnp_ssdp_packet_getlocation(packet)))
      reason = "incomplete_advertisement";
    else if (!(work->packet = mupnp_controlpoint_clone_ssdp(packet)))
      reason = "allocation_failed";
  }

  if (!reason) {
    mupnp_controlpoint_lock(ctrlPoint);
    mUpnpControlPointWorkQueue* queue = ctrlPoint->discoveryWorkQueue;
    if (ctrlPoint->stopping || !queue)
      reason = "stopping";
    else if (mupnp_controlpoint_duplicate_work(ctrlPoint, queue, work))
      reason = "duplicate_pending";
    else {
      mUpnpDevice* found = mupnp_controlpoint_getdevicebyudn(ctrlPoint, work->udn);
      mUpnpDevice* root = found ? mupnp_device_getrootdevice(found) : NULL;
      mupnp_strncpy(work->rootUdn, root ? mupnp_device_getudn(root) : work->udn, sizeof(work->rootUdn));
      work->rootUdn[sizeof(work->rootUdn) - 1] = '\0';
      if (queue->count >= MUPNP_DISCOVERY_QUEUE_LIMIT) {
        reason = "queue_full";
      } else {
        /* Repeated advertisements for the currently registered location
           refresh expiry, but do not supersede an alternate in flight. */
        work->refreshOnly = root
            && mupnp_streq(mupnp_ssdp_packet_getlocation(mupnp_device_getssdppacket(root)),
                mupnp_ssdp_packet_getlocation(work->packet));
        if (!work->refreshOnly)
          mupnp_controlpoint_invalidate_discovery(ctrlPoint, work->udn, work->rootUdn, NULL);
        work->epoch = ctrlPoint->discoveryEpoch;
        mUpnpDiscoveryWork** end = &queue->first;
        while (*end)
          end = &(*end)->next;
        *end = work;
        ++queue->count;
      }
    }
    mupnp_controlpoint_unlock(ctrlPoint);
  }

  mupnp_controlpoint_trace(trace, "ssdp_ingress", "received", NULL, 0);
  if (reason) {
    mupnp_controlpoint_trace(trace, "candidate_terminal", "skipped", reason, 0);
    if (work)
      mupnp_controlpoint_free_work(work);
    return true;
  }

  /* Publish ingress before a worker may start the same candidate. A
   * concurrent stop can detach it but cannot free the producer's work. */
  mupnp_controlpoint_lock(ctrlPoint);
  const bool detached = work->detached;
  if (!detached) {
    work->ready = true;
    mupnp_controlpoint_wake_discovery(ctrlPoint->discoveryWorkQueue);
  }
  mupnp_controlpoint_unlock(ctrlPoint);
  if (detached) {
    mupnp_controlpoint_trace(trace, "candidate_terminal", "skipped", "stopping", 0);
    mupnp_controlpoint_free_work(work);
  }
  return true;
}
#endif

bool mupnp_controlpoint_startdiscoveryworkers(mUpnpControlPoint* ctrlPoint)
{
#ifndef MUPNP_ASYNC_SSDP_FETCH
  (void)ctrlPoint;
  return false;
#else
  mUpnpControlPointWorkQueue* queue = calloc(1, sizeof(*queue));
  if (!queue)
    return false;
  mupnp_controlpoint_lock(ctrlPoint);
  if (ctrlPoint->stopping || ctrlPoint->discoveryWorkQueue) {
    mupnp_controlpoint_unlock(ctrlPoint);
    free(queue);
    return false;
  }
  ctrlPoint->discoveryWorkQueue = queue;
  mupnp_controlpoint_unlock(ctrlPoint);
  for (unsigned i = 0; i < MUPNP_DISCOVERY_WORKERS; ++i) {
    mUpnpDiscoveryWorker* worker = &queue->workers[i];
    worker->ctrlPoint = ctrlPoint;
    worker->wake = mupnp_cond_new();
    worker->thread = mupnp_thread_new();
    if (!worker->wake || !worker->thread)
      goto failed;
    mupnp_thread_setuserdata(worker->thread, worker);
    mupnp_thread_setaction(worker->thread, mupnp_controlpoint_discovery_worker);
    if (!mupnp_thread_start(worker->thread))
      goto failed;
  }
  return true;

failed:
  mupnp_controlpoint_stopdiscoveryworkers(ctrlPoint);
  return false;
#endif
}

static void mupnp_controlpoint_stopdiscoveryworkers(mUpnpControlPoint* ctrlPoint)
{
  mupnp_controlpoint_lock(ctrlPoint);
  mUpnpControlPointWorkQueue* queue = ctrlPoint->discoveryWorkQueue;
  ctrlPoint->discoveryWorkQueue = NULL;
  mUpnpDiscoveryWork* removed = NULL;
  if (queue) {
    for (unsigned i = 0; i < MUPNP_DISCOVERY_WORKERS; ++i)
      if (queue->workers[i].active)
        queue->workers[i].active->superseded = true;
    while (queue->first) {
      mUpnpDiscoveryWork* work = queue->first;
      queue->first = work->next;
      if (!work->ready) {
        work->detached = true;
      } else {
        work->next = removed;
        removed = work;
      }
    }
    mupnp_controlpoint_wake_discovery(queue);
  }
  mupnp_controlpoint_unlock(ctrlPoint);
  if (!queue)
    return;

  for (unsigned i = 0; i < MUPNP_DISCOVERY_WORKERS; ++i) {
    mUpnpDiscoveryWorker* worker = &queue->workers[i];
    if (worker->thread) {
      mupnp_thread_stop_with_cond(worker->thread, worker->wake);
      mupnp_thread_delete(worker->thread);
    }
    if (worker->wake)
      mupnp_cond_delete(worker->wake);
  }
  free(queue);
  while (removed) {
    mUpnpDiscoveryWork* next = removed->next;
    mupnp_controlpoint_trace(removed->trace, "candidate_terminal", "skipped", "stopping", 0);
    mupnp_controlpoint_free_work(removed);
    removed = next;
  }
}

static void mupnp_controlpoint_fetch_ssdp_copy(mUpnpControlPoint* ctrlPoint,
    mUpnpSSDPPacket* source, mUpnpDiscoveryTrace trace)
{
  mupnp_controlpoint_trace(trace, "ssdp_ingress", "received", NULL, 0);
  mUpnpSSDPPacket* packet = mupnp_controlpoint_clone_ssdp(source);
  if (!packet) {
    mupnp_controlpoint_trace(trace, "candidate_terminal", "skipped", "allocation_failed", 0);
    return;
  }
  mupnp_controlpoint_fetchdevice(ctrlPoint, packet, trace, NULL);
  mupnp_ssdp_packet_delete(packet);
}

void mupnp_controlpoint_acceptssdp(mUpnpControlPoint* ctrlPoint, mUpnpSSDPPacket* packet, bool response)
{
  mUpnpDiscoveryTrace trace = mupnp_controlpoint_ingress_trace(ctrlPoint, response ? "search_response" : "notify");
#ifdef MUPNP_ASYNC_SSDP_FETCH
  if (mupnp_controlpoint_queue_discovery(ctrlPoint, packet, trace))
    return;
#endif
  mupnp_controlpoint_fetch_ssdp_copy(ctrlPoint, packet, trace);
}

/* The public injected-add entry point stays synchronous for existing clients. */
void mupnp_controlpoint_adddevicebyssdppacket(mUpnpControlPoint* ctrlPoint, mUpnpSSDPPacket* packet)
{
  if (ctrlPoint && packet)
    mupnp_controlpoint_fetch_ssdp_copy(ctrlPoint, packet, mupnp_controlpoint_ingress_trace(ctrlPoint, "injected"));
}

/****************************************
 * mupnp_controlpoint_removedevicebyssdppacket
 ****************************************/

void mupnp_controlpoint_removedevicebyssdppacket(mUpnpControlPoint* ctrlPoint, mUpnpSSDPPacket* ssdpPkt)
{
  const char* usn;
  char udn[MUPNP_UDN_LEN_MAX];
  mUpnpDevice* dev;
  MUPNP_DEVICE_LISTENER listener = mupnp_controlpoint_getdevicelistener(ctrlPoint);

  mupnp_log_debug_l4("Entering...\n");

  usn = mupnp_ssdp_packet_getusn(ssdpPkt);
  mupnp_usn_getudn(usn, udn, sizeof(udn));

  mupnp_controlpoint_lock(ctrlPoint);

  dev = mupnp_controlpoint_getdevicebyudn(ctrlPoint, udn);
  mUpnpDevice* root = dev ? mupnp_device_getrootdevice(dev) : NULL;
  const char* rootUdn = root ? mupnp_device_getudn(root) : udn;
  const char* source = mupnp_ssdp_packet_getremoteaddress(ssdpPkt);
  mupnp_controlpoint_invalidate_discovery(ctrlPoint, udn, rootUdn, source);

  mUpnpDevice* cachedDevice = root ? root : dev;
  mUpnpSSDPPacket* cached = cachedDevice ? mupnp_device_getssdppacket(cachedDevice) : NULL;
  if (dev == NULL || (cached && !mupnp_controlpoint_same_ssdp_peer(source,
          mupnp_ssdp_packet_getremoteaddress(cached)))) {
    mupnp_controlpoint_unlock(ctrlPoint);
    return;
  }

  /* Never retain a borrowed registry object across a user callback while a
   * second worker can replace it. The copied UDN is sufficient to notify. */
  mupnp_device_delete(dev);
  mupnp_controlpoint_unlock(ctrlPoint);
  if (listener)
    listener(ctrlPoint, udn, mUpnpDeviceStatusRemoved);

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************************************************
 * M-SEARCH
 ****************************************************************************/

/**
 * Do an M-SEARCH to look for devices in the network.
 *
 * @param ctrlPoint The control point in question
 * @param target The Search Target parameter (ex. "ssdp:all")
 */
static uint64_t mupnp_controlpoint_begin_ssdp_search(mUpnpControlPoint* ctrlPoint)
{
  mupnp_controlpoint_lock(ctrlPoint);
  uint64_t scan = ctrlPoint->diagnosticScan;
  if (scan) {
    mupnp_ssdp_diagnostic_add(&ctrlPoint->diagnosticSearchCalls, 1);
    ++ctrlPoint->diagnosticSearchesInFlight;
  }
  mupnp_controlpoint_unlock(ctrlPoint);
  return scan;
}

static void mupnp_controlpoint_finish_ssdp_search(mUpnpControlPoint* ctrlPoint,
    uint64_t scan, const mUpnpSsdpSendCounters* counters)
{
  if (!scan)
    return;
  mupnp_controlpoint_lock(ctrlPoint);
  if (ctrlPoint->diagnosticScan == scan) {
    --ctrlPoint->diagnosticSearchesInFlight;
    mupnp_ssdp_diagnostic_add(&ctrlPoint->diagnosticSendsAttempted, counters->attempted);
    mupnp_ssdp_diagnostic_add(&ctrlPoint->diagnosticSendsSucceeded, counters->succeeded);
    mupnp_ssdp_diagnostic_add(&ctrlPoint->diagnosticSendsFailed, counters->failed);
  }
  mupnp_controlpoint_unlock(ctrlPoint);
}

static bool mupnp_controlpoint_search_core(mUpnpControlPoint* ctrlPoint, const char* target, bool reportSearch)
{
  mUpnpSSDPRequest* ssdpReq;
  mUpnpSSDPResponseServerList* ssdpResServerList;
  int i = 0;
  bool retval = false;

  mupnp_log_debug_l4("Entering...\n");

  uint64_t scan = reportSearch ? mupnp_controlpoint_begin_ssdp_search(ctrlPoint) : 0;
  mUpnpSsdpSendCounters counters = { 0 };
  ssdpReq = mupnp_ssdprequest_new();
  mupnp_ssdprequest_setmethod(ssdpReq, MUPNP_HTTP_MSEARCH);
  mupnp_ssdprequest_setst(ssdpReq, target);
  mupnp_ssdprequest_setmx(ssdpReq, mupnp_controlpoint_getssdpsearchmx(ctrlPoint));
  mupnp_ssdprequest_setman(ssdpReq, MUPNP_MAN_DISCOVER);

  mupnp_log_debug("Announcing %d times.\n", mupnp_ssdp_getannouncecount());
  mupnp_ssdprequest_print(ssdpReq);

  for (i = 0; i < mupnp_ssdp_getannouncecount(); i++) {
    ssdpResServerList = mupnp_controlpoint_getssdpresponseserverlist(ctrlPoint);
    retval = (mupnp_ssdpresponse_serverlist_post_observed(ssdpResServerList, ssdpReq, scan ? &counters : NULL) || retval);
    mupnp_wait(MUPNP_CONTROLPOINT_SSDP_MIN_DELAY);
  }

  mupnp_ssdprequest_delete(ssdpReq);
  mupnp_controlpoint_finish_ssdp_search(ctrlPoint, scan, &counters);

  mupnp_log_debug_l4("Leaving...\n");

  return retval;
}

bool mupnp_controlpoint_search(mUpnpControlPoint* ctrlPoint, const char* target)
{
  return mupnp_controlpoint_search_core(ctrlPoint, target, true);
}

/****************************************
 * mupnp_controlpoint_ipchanged
 ****************************************/

bool mupnp_controlpoint_ipchanged(mUpnpControlPoint* ctrlPoint)
{
  mUpnpNetworkInterfaceList *current, *added, *removed;
  mUpnpNetworkInterface* netIf;
  mUpnpDevice *dev, *tmp;
  mUpnpSSDPPacket* ssdpPkt;
  char* address;

  mupnp_log_debug_l4("Entering...\n");

  current = mupnp_net_interfacelist_new();
  added = mupnp_net_interfacelist_new();
  removed = mupnp_net_interfacelist_new();

  if (current == NULL || added == NULL || removed == NULL) {
    if (current != NULL)
      mupnp_net_interfacelist_delete(current);
    if (added != NULL)
      mupnp_net_interfacelist_delete(added);
    if (removed != NULL)
      mupnp_net_interfacelist_delete(removed);
    return false;
  }

  /* Get Interface changes */
  mupnp_net_gethostinterfaces(current);
  mupnp_net_interfacelist_getchanges(ctrlPoint->ifCache, current, added, removed);

  /* Remove all devices registered through old interface */
  for (netIf = mupnp_net_interfacelist_gets(removed);
       netIf != NULL;
       netIf = mupnp_net_interface_next(netIf)) {
    mupnp_controlpoint_lock(ctrlPoint);
    tmp = mupnp_controlpoint_getdevices(ctrlPoint);
    while (tmp != NULL) {
      dev = tmp;
      tmp = mupnp_device_next(dev);
      ssdpPkt = mupnp_device_getssdppacket(dev);
      address = mupnp_ssdp_packet_getlocaladdress(ssdpPkt);

      if (address != NULL && mupnp_strcmp(address, mupnp_net_interface_getaddress(netIf)) == 0) {
        /* This device has been received from the
                                   removed interface, so it does not exist */
        mupnp_controlpoint_unlock(ctrlPoint);
        mupnp_controlpoint_removedevicebyssdppacket(ctrlPoint,
            ssdpPkt);
        mupnp_controlpoint_lock(ctrlPoint);
        address = NULL;
        dev = NULL;
        ssdpPkt = NULL;
      }
    }
    mupnp_controlpoint_unlock(ctrlPoint);
  }

  /* Launch new M-SEARCH */
  mupnp_controlpoint_search_core(ctrlPoint, MUPNP_ST_ROOT_DEVICE, false);

  /**** Cache current interfaces ****/
  mupnp_net_gethostinterfaces(ctrlPoint->ifCache);

  mupnp_net_interfacelist_delete(current);
  mupnp_net_interfacelist_delete(added);
  mupnp_net_interfacelist_delete(removed);

  mupnp_log_debug_l4("Leaving...\n");

  return true;
}

/****************************************
 * mupnp_controlpoint_ssdplistner
 ****************************************/

static void mupnp_controlpoint_ssdplistner(mUpnpSSDPPacket* ssdpPkt)
{
  mUpnpControlPoint* ctrlPoint;
  MUPNP_SSDP_LISTNER listener;

  mupnp_log_debug_l4("Entering...\n");

  ctrlPoint = (mUpnpControlPoint*)mupnp_ssdp_packet_getuserdata(ssdpPkt);
  if (ctrlPoint == NULL)
    return;

  /* We filter out all but rootdevice, since it must be advertized by all
   * devices. This way we avoid lots of device updates during advertizement
   * cycle. */
  if (mupnp_ssdp_packet_isrootdevice(ssdpPkt) == true) {
    if (mupnp_ssdp_packet_isalive(ssdpPkt) == true)
      mupnp_controlpoint_acceptssdp(ctrlPoint, ssdpPkt, false);
    else if (mupnp_ssdp_packet_isbyebye(ssdpPkt) == true)
      mupnp_controlpoint_removedevicebyssdppacket(ctrlPoint, ssdpPkt);
  }

  listener = mupnp_controlpoint_getssdplistener(ctrlPoint);
  if (listener != NULL)
    listener(ssdpPkt);

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_controlpoint_ssdpresponselistner
 ****************************************/

static void mupnp_controlpoint_ssdpresponselistner(mUpnpSSDPPacket* ssdpPkt)
{
  mUpnpControlPoint* ctrlPoint;
  MUPNP_SSDP_RESPONSE_LISTNER listener;

  mupnp_log_debug_l4("Entering...\n");

  ctrlPoint = (mUpnpControlPoint*)mupnp_ssdp_packet_getuserdata(ssdpPkt);
  if (ctrlPoint == NULL)
    return;

  mupnp_controlpoint_acceptssdp(ctrlPoint, ssdpPkt, true);

  listener = mupnp_controlpoint_getssdpresponselistener(ctrlPoint);
  if (listener != NULL)
    listener(ssdpPkt);

  mupnp_log_debug_l4("Leaving...\n");
}

#endif
