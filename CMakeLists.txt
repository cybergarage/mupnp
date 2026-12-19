cmake_minimum_required(VERSION 3.5)

# Keep a single source list for the host library and ESP-IDF component.
set(MUPNP_SRCS
  src/mupnp/action.c
  src/mupnp/action_list.c
  src/mupnp/argument.c
  src/mupnp/argument_list.c
  src/mupnp/control/action_ctrl.c
  src/mupnp/control/action_request.c
  src/mupnp/control/action_response.c
  src/mupnp/control/control_function.c
  src/mupnp/control/query_ctrl.c
  src/mupnp/control/query_request.c
  src/mupnp/control/query_response.c
  src/mupnp/controlpoint.c
  src/mupnp/controlpoint_event.c
  src/mupnp/controlpoint_http_server.c
  src/mupnp/device.c
  src/mupnp/device_advertiser.c
  src/mupnp/device_http_server.c
  src/mupnp/device_list.c
  src/mupnp/device_ssdp_server.c
  src/mupnp/event/eventlistener_list.c
  src/mupnp/event/notify_request.c
  src/mupnp/event/property.c
  src/mupnp/event/property_list.c
  src/mupnp/event/subscriber.c
  src/mupnp/event/subscriber_list.c
  src/mupnp/event/subscription.c
  src/mupnp/event/subscription_request.c
  src/mupnp/event/subscription_response.c
  src/mupnp/http/http.c
  src/mupnp/http/http_date.c
  src/mupnp/http/http_header.c
  src/mupnp/http/http_header_list.c
  src/mupnp/http/http_packet.c
  src/mupnp/http/http_persistent_connection.c
  src/mupnp/http/http_request.c
  src/mupnp/http/http_response.c
  src/mupnp/http/http_server.c
  src/mupnp/http/http_server_list.c
  src/mupnp/icon.c
  src/mupnp/icon_list.c
  src/mupnp/io/file.c
  src/mupnp/io/file_list.c
  src/mupnp/net/datagram_packet.c
  src/mupnp/net/interface.c
  src/mupnp/net/interface_function.c
  src/mupnp/net/interface_list.c
  src/mupnp/net/net_function.c
  src/mupnp/net/socket.c
  src/mupnp/net/socket_list.c
  src/mupnp/net/uri.c
  src/mupnp/net/url.c
  src/mupnp/service.c
  src/mupnp/service_list.c
  src/mupnp/service_notify.c
  src/mupnp/service_ssdp_server.c
  src/mupnp/service_std_dcp.c
  src/mupnp/servicestate_table.c
  src/mupnp/soap/soap.c
  src/mupnp/soap/soap_request.c
  src/mupnp/soap/soap_response.c
  src/mupnp/ssdp/httpmu_socket.c
  src/mupnp/ssdp/httpu_socket.c
  src/mupnp/ssdp/ssdp.c
  src/mupnp/ssdp/ssdp_packet.c
  src/mupnp/ssdp/ssdp_request.c
  src/mupnp/ssdp/ssdp_response.c
  src/mupnp/ssdp/ssdp_response_server.c
  src/mupnp/ssdp/ssdp_response_server_list.c
  src/mupnp/ssdp/ssdp_server.c
  src/mupnp/ssdp/ssdp_server_list.c
  src/mupnp/ssdp/ssdp_socket.c
  src/mupnp/statevariable.c
  src/mupnp/std/av/cmediarenderer.c
  src/mupnp/upnp_function.c
  src/mupnp/upnp_status.c
  src/mupnp/util/cond.c
  src/mupnp/util/dictionary.c
  src/mupnp/util/dictionary_elem.c
  src/mupnp/util/list.c
  src/mupnp/util/log.c
  src/mupnp/util/mutex.c
  src/mupnp/util/string.c
  src/mupnp/util/string_function.c
  src/mupnp/util/string_tokenizer.c
  src/mupnp/util/thread.c
  src/mupnp/util/thread_list.c
  src/mupnp/util/time.c
  src/mupnp/util/time_wince.c
  src/mupnp/xml/xml_attribute.c
  src/mupnp/xml/xml_attribute_list.c
  src/mupnp/xml/xml_function.c
  src/mupnp/xml/xml_node.c
  src/mupnp/xml/xml_node_list.c
  src/mupnp/xml/xml_parser.c
  src/mupnp/xml/xml_parser_expat.c
  src/mupnp/xml/xml_parser_libxml2.c
  )

# ESP-IDF evaluates components before its top-level project() call. Do not run
# the standalone host build or dependency discovery in this branch.
if(ESP_PLATFORM)
  idf_component_register(
    SRCS ${MUPNP_SRCS}
    INCLUDE_DIRS include
    REQUIRES esp_netif lwip pthread esp_timer esp_hw_support
    PRIV_REQUIRES espressif__expat)
  target_compile_definitions(${COMPONENT_LIB} PUBLIC
    MUPNP_XMLPARSER_EXPAT
    HAVE_STDINT_H
    HAVE_GMTIME_R
    HAVE_SNPRINTF)
  foreach(required_config CONFIG_LWIP_IPV4 CONFIG_LWIP_SO_REUSE CONFIG_VFS_SUPPORT_SELECT)
    if(NOT ${required_config})
      message(FATAL_ERROR "mUPnP requires ${required_config}=y; see doc/espidf.md")
    endif()
  endforeach()
  if(NOT CONFIG_LWIP_SO_REUSE_RXTOALL)
    message(WARNING "Enable CONFIG_LWIP_SO_REUSE_RXTOALL when using multiple SSDP listeners")
  endif()
  return()
endif()

project(mUPnP LANGUAGES C)

#
# Build options
#

# The sources are configured with MUPNP_* macros, the same ones Autotools
# defines. The former CG_* option names never reached the sources; they are
# still accepted as deprecated aliases. Defaults match ./configure.
option(MUPNP_HTTP_CURL "Enable Libcurl support" OFF)
option(MUPNP_HTTP_USE_PERSISTENT_CONNECTIONS
  "Enable persistent connections support" ON)
option(MUPNP_NET_USE_ANYADDR
  "Bind servers to INADDR_ANY instead of registering an explicit server for each interface" OFF)
option(MUPNP_OPTIMIZED_CP_MODE "Enable optimized control point mode" OFF)
option(MUPNP_USE_CFILE "Enable file functions" OFF)
option(MUPNP_USE_OPENSSL "Enable OpenSSL support" OFF)
option(MUPNP_XMLPARSER_LIBXML2 "Use Libxml2 instead of Expat for XML parsing" OFF)

foreach(OPT
    HTTP_CURL HTTP_USE_PERSISTENT_CONNECTIONS NET_USE_ANYADDR
    OPTIMIZED_CP_MODE USE_CFILE USE_OPENSSL XMLPARSER_LIBXML2)
  if(DEFINED CG_${OPT})
    message(DEPRECATION "CG_${OPT} is deprecated; use MUPNP_${OPT}")
    set(MUPNP_${OPT} ${CG_${OPT}})
  endif()
  if(MUPNP_${OPT})
    add_definitions(-DMUPNP_${OPT})
  endif()
endforeach()

if(NOT MUPNP_XMLPARSER_LIBXML2)
  add_definitions(-DMUPNP_XMLPARSER_EXPAT)
endif()

#
# Compiler related
#

if(MSVC)
  set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /MP")
endif(MSVC)

#
# Host library target
#

include_directories(include)
add_library(MUPNP STATIC ${MUPNP_SRCS})
include(CheckCSourceCompiles)
check_c_source_compiles([=[
#ifndef __STDC_WANT_LIB_EXT1__
#define __STDC_WANT_LIB_EXT1__ 1
#endif
#include <stdio.h>
int main(void)
{
  FILE *file = NULL;
  int (*open_file)(FILE **, const char *, const char *) = &fopen_s;
  return open_file(&file, "conftest", "r");
}
]=] MUPNP_HAVE_FOPEN_S FAIL_REGEX "incompatible pointer|different types|C4028|C4047|C4113")
if(MUPNP_HAVE_FOPEN_S)
  target_compile_definitions(MUPNP PRIVATE HAVE_FOPEN_S=1)
endif()
if(WIN32)
  target_link_libraries(MUPNP PUBLIC ws2_32 iphlpapi rpcrt4)
endif()

option(MUPNP_ENABLE_PLATFORM_SMOKE "Build isolated platform regression checks" OFF)
if(MUPNP_ENABLE_PLATFORM_SMOKE)
  enable_testing()
  configure_file(test/platform-smoke.c.in platform-smoke.c COPYONLY)
  add_executable(mupnp_platform_smoke ${CMAKE_CURRENT_BINARY_DIR}/platform-smoke.c)
  target_link_libraries(mupnp_platform_smoke PRIVATE MUPNP)
  add_test(NAME platform_smoke COMMAND mupnp_platform_smoke)
  set_tests_properties(platform_smoke PROPERTIES TIMEOUT 30)
endif()

#
# Optional subdirectories
#

option(MUPNP_ENABLE_RENDERER_TESTS "Build isolated renderer API checks" OFF)
if(MUPNP_ENABLE_RENDERER_TESTS)
  enable_testing()
  add_executable(mupnp_renderer_test test/RendererTest.c)
  target_include_directories(mupnp_renderer_test PRIVATE src/mupnp/std/av)
  target_link_libraries(mupnp_renderer_test PRIVATE MUPNP)
  if(UNIX)
    target_sources(mupnp_renderer_test PRIVATE test/RendererNetworkGuard.c)
  endif()
  add_executable(mupnp_renderer_lifecycle_test test/RendererLifecycleTest.c src/mupnp/std/av/cmediarenderer.c)
  target_compile_definitions(mupnp_renderer_lifecycle_test PRIVATE
    mupnp_device_start=mupnp_test_device_start
    mupnp_device_stop=mupnp_test_device_stop
    mupnp_device_isrunning=mupnp_test_device_isrunning)
  target_link_libraries(mupnp_renderer_lifecycle_test PRIVATE MUPNP)
  add_executable(mupnp_avchk_lifecycle_test test/AvChkLifecycleTest.c)
  target_link_libraries(mupnp_avchk_lifecycle_test PRIVATE MUPNP)
  if(UNIX)
    target_sources(mupnp_renderer_lifecycle_test PRIVATE test/RendererNetworkGuard.c)
    target_sources(mupnp_avchk_lifecycle_test PRIVATE test/RendererNetworkGuard.c)
  endif()
  add_test(NAME renderer_lifecycle COMMAND mupnp_renderer_lifecycle_test)
  add_test(NAME avchk_lifecycle COMMAND mupnp_avchk_lifecycle_test)
  add_test(NAME renderer_api COMMAND mupnp_renderer_test)
  set_tests_properties(renderer_api PROPERTIES TIMEOUT 10)
endif()

option(MUPNP_ENABLE_EXAMPLES "Build examples" ON)
option(MUPNP_ENABLE_TEST "Build tests" OFF)

if(MUPNP_ENABLE_EXAMPLES)
  add_subdirectory(examples)
endif()

if(MUPNP_ENABLE_TEST)
  enable_testing()
  add_subdirectory(test)
endif()

#
# Dependencies
#

if(NOT WIN32)
  find_library(LIBUUID_LIBRARY uuid)
  find_path(LIBUUID_INCLUDE_DIR uuid/uuid.h)
  if(LIBUUID_LIBRARY AND LIBUUID_INCLUDE_DIR)
    # TODO: try_compile() for HAVE_UUID_UNPARSE_LOWER
    add_definitions(
      -DHAVE_LIBUUID
      -DHAVE_UUID_UNPARSE_LOWER
      -DHAVE_UUID_UUID_H
      )
    include_directories(${LIBUUID_INCLUDE_DIR})
    target_link_libraries(MUPNP PUBLIC ${LIBUUID_LIBRARY})
    message(STATUS "Found libuuid: ${LIBUUID_LIBRARY}")
  else()
    message(WARNING "libuuid not found. Install uuid-dev package for UUID support.")
  endif()
endif(NOT WIN32)

if(MUPNP_HTTP_CURL)
  find_package(CURL REQUIRED)
  include_directories(${CURL_INCLUDE_DIRS})
  target_link_libraries(MUPNP PUBLIC ${CURL_LIBRARIES})
endif(MUPNP_HTTP_CURL)

if(MUPNP_USE_OPENSSL)
  find_package(OpenSSL REQUIRED)
  include_directories(${OPENSSL_INCLUDE_DIR})
  target_link_libraries(MUPNP PUBLIC ${OPENSSL_LIBRARIES})
endif(MUPNP_USE_OPENSSL)

if(MUPNP_XMLPARSER_LIBXML2)
  find_package(LibXml2 REQUIRED)
  add_definitions(${LIBXML2_DEFINITIONS})
  include_directories(${LIBXML2_INCLUDE_DIR})
  target_link_libraries(MUPNP PUBLIC ${LIBXML2_LIBRARIES})
else(MUPNP_XMLPARSER_LIBXML2)
  find_library(LIBEXPAT_LIBRARY expat)
  find_path(LIBEXPAT_INCLUDE_DIR expat.h PATH_SUFFIXES expat)
  include_directories(${LIBEXPAT_INCLUDE_DIR})
  target_link_libraries(MUPNP PUBLIC ${LIBEXPAT_LIBRARY})
  if(APPLE)
    find_package(LibXml2)
    if(LIBXML2_FOUND)
      include_directories(${LIBXML2_INCLUDE_DIR})
      target_link_libraries(MUPNP PUBLIC ${LIBXML2_LIBRARIES})
    endif()
  endif()
endif(MUPNP_XMLPARSER_LIBXML2)

#
# Installation
#

install(DIRECTORY include/mupnp/ DESTINATION include/mupnp
  FILES_MATCHING PATTERN "*.h")
install(TARGETS MUPNP ARCHIVE DESTINATION lib LIBRARY DESTINATION lib
  RUNTIME DESTINATION bin)
