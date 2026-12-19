/* Deterministic loopback-only SSDP description-fetch regressions. */
#include "TestDevice.h"
#include <boost/test/unit_test.hpp>
#include <mupnp/util/log.h>
#include <cstdio>
#include <vector>
#if !defined(WIN32)
#include <arpa/inet.h>
#include "../src/mupnp/ssdp/diagnostics_internal.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <system_error>
#include <mutex>
#include <memory>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <utility>
#include <unistd.h>

namespace {
const char* description = "<root><device><deviceType>urn:schemas-upnp-org:device:Basic:1</deviceType><friendlyName>Loopback</friendlyName><UDN>uuid:fetch-root</UDN><deviceList><device><deviceType>urn:schemas-upnp-org:device:Basic:1</deviceType><UDN>uuid:fetch-child</UDN></device></deviceList></device></root>";
struct FetchServer {
  int socketFd;
  int port;
  std::mutex mutex;
  std::condition_variable cond;
  bool released = false;
  std::atomic<bool> stopped { false };
  std::atomic<int> requests { 0 };
  std::atomic<int> resolvedServiceGets { 0 };
  std::thread worker;
  FetchServer(bool scpdFixture = false, const std::string& rootUdn = "uuid:fetch-root")
  {
    socketFd = socket(AF_INET, SOCK_STREAM, 0);
    BOOST_REQUIRE(socketFd >= 0);
    sockaddr_in addr { };
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    BOOST_REQUIRE(bind(socketFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    BOOST_REQUIRE(getsockname(socketFd, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    port = ntohs(addr.sin_port);
    BOOST_REQUIRE(listen(socketFd, 8) == 0);
    worker = std::thread([this, scpdFixture, rootUdn] {
      while (!stopped) {
        pollfd fd { socketFd, POLLIN, 0 };
        if (poll(&fd, 1, 50) <= 0)
          continue;
        int client = accept(socketFd, nullptr, nullptr);
        if (client < 0)
          continue;
#ifdef SO_NOSIGPIPE
        const int noSignal = 1;
        setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &noSignal, sizeof(noSignal));
#endif
        // Read the request before releasing the response. Closing a TCP
        // connection with unread request bytes can reset the client and
        // discard its response, notably when this fixture is already released.
        timeval timeout { 1, 0 };
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        std::array<char, 4096> request {};
        std::string headers;
        while (headers.size() < request.size() && headers.find("\r\n\r\n") == std::string::npos) {
          auto n = recv(client, request.data(), request.size() - headers.size(), 0);
          if (n <= 0)
            break;
          headers.append(request.data(), static_cast<std::size_t>(n));
        }
        if (headers.find("\r\n\r\n") == std::string::npos) {
          close(client);
          continue;
        }
        requests++;
        {
          std::unique_lock<std::mutex> lock(mutex);
          cond.wait(lock, [this] { return released || stopped; });
        }
        std::string body(description);
        body.replace(body.find("uuid:fetch-root"), std::strlen("uuid:fetch-root"), rootUdn);
        if (rootUdn != "uuid:fetch-root")
          body.replace(body.find("uuid:fetch-child"), std::strlen("uuid:fetch-child"), rootUdn + "-child");
        std::string status = "200 OK";
        if (scpdFixture) {
          const auto methodLine = headers.substr(0, headers.find("\r\n"));
          if (methodLine.find("GET /incomplete-scpd.xml ") == 0) {
            close(client);
            continue;
          }
          if (methodLine.find("GET /missing-scpd.xml ") == 0) {
            status = "404 Not Found";
            body.clear();
          }
          else if (methodLine.find("GET /empty-scpd.xml ") == 0)
            body = "<scpd xmlns=\"urn:schemas-upnp-org:service-1-0\"><specVersion><major>1</major><minor>0</minor></specVersion><actionList/><serviceStateTable/></scpd>";
          else if (methodLine.find("GET /broken.xml ") == 0)
            body = "<scpd><actionList><action><name>MustNotExpose</name></action></actionList>";
          else if (methodLine.find("GET /device/services/working.xml?v=x%2Fy ") == 0) {
            resolvedServiceGets++;
            body = "<scpd xmlns=\"urn:schemas-upnp-org:service-1-0\"><specVersion><major>1</major><minor>0</minor></specVersion><actionList><action><name>GetExample</name></action></actionList><serviceStateTable/></scpd>";
          }
          else {
            body.insert(body.find("<deviceList>"),
                "<serviceList>"
                "<service><serviceType>urn:example:test:service:Broken:1</serviceType><serviceId>urn:example:test:serviceId:Broken</serviceId><SCPDURL>/broken.xml</SCPDURL></service>"
                "<service><serviceType>urn:example:test:service:Working:1</serviceType><serviceId>urn:example:test:serviceId:Working</serviceId>"
                "<SCPDURL>../services/./working.xml?v=x%2Fy</SCPDURL>"
                "<controlURL>/control/./allowed?arg=a%2Fb</controlURL>"
                "<eventSubURL>?subscribe=1</eventSubURL></service>"
                "</serviceList>");
          }
        }
        std::string response = "HTTP/1.1 " + status + "\r\nContent-Type: text/xml\r\nConnection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
#ifdef MSG_NOSIGNAL
        send(client, response.data(), response.size(), MSG_NOSIGNAL);
#else
        send(client, response.data(), response.size(), 0);
#endif
        close(client);
      }
    });
  }
  void release()
  {
    std::lock_guard<std::mutex> lock(mutex);
    released = true;
    cond.notify_all();
  }
  ~FetchServer()
  {
    stopped = true;
    release();
    worker.join();
    close(socketFd);
  }
  std::string url(const char* path = "/description.xml") { return "http://127.0.0.1:" + std::to_string(port) + path; }
};
// The gate must open before joining on exceptional exits, including when
// a test assertion unwinds before the test explicitly releases the server.
template <typename Result>
class FetchTask {
  FetchServer& gate;
  std::future<Result> completion;
  std::thread worker;

public:
  template <typename Callback>
  FetchTask(FetchServer& gate, Callback callback)
      : gate(gate)
  {
    std::packaged_task<Result()> task(std::move(callback));
    completion = task.get_future();
    worker = std::thread(std::move(task));
  }

  ~FetchTask() noexcept
  {
    if (worker.joinable()) {
      gate.release();
      worker.join();
    }
  }

  template <typename Rep, typename Period>
  std::future_status wait_for(const std::chrono::duration<Rep, Period>& duration) const
  {
    return completion.wait_for(duration);
  }

  Result get()
  {
    completion.wait();
    worker.join();
    return completion.get();
  }
};

struct FetchPacket {
  mUpnpSSDPPacket* packet = mupnp_ssdp_packet_new();
  FetchPacket(const std::string& url, const char* udn = "uuid:fetch-root")
  {
    std::string headers = "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nLOCATION: " + url + "\r\nUSN: " + udn + "::upnp:rootdevice\r\nST: upnp:rootdevice\r\n\r\n";
    mupnp_ssdp_packet_setheader(packet, &headers[0]);
    mupnp_socket_datagram_packet_setlocaladdress(mupnp_ssdp_packet_getdatagrampacket(packet), "127.0.0.1");
    mupnp_ssdp_packet_settimestamp(packet, mupnp_getcurrentsystemtime());
  }
  ~FetchPacket() { mupnp_ssdp_packet_delete(packet); }
};
void waitForRequest(FetchServer& server)
{
  for (int n = 0; n < 200 && server.requests == 0; n++)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  BOOST_CHECK_EQUAL(server.requests.load(), 1);
}
}
#if !defined(MUPNP_HTTP_CURL) && !defined(ESP_PLATFORM)
extern "C" bool mupnp_controlpoint_startdiscoveryworkers(mUpnpControlPoint*);
extern "C" void mupnp_controlpoint_acceptssdp(mUpnpControlPoint*, mUpnpSSDPPacket*, bool);

namespace {
bool waitForDiscoveryDevice(mUpnpControlPoint* cp, const char* udn)
{
  for (int n = 0; n < 200; ++n) {
    mupnp_controlpoint_lock(cp);
    const bool present = mupnp_controlpoint_getdevicebyudn(cp, udn) != nullptr;
    mupnp_controlpoint_unlock(cp);
    if (present)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

struct AsyncDiscoveryTraceCapture {
  std::mutex mutex;
  std::vector<std::string> lines;
  static void append(const char* data, std::size_t size, void* context)
  {
    auto* self = static_cast<AsyncDiscoveryTraceCapture*>(context);
    std::lock_guard<std::mutex> lock(self->mutex);
    self->lines.emplace_back(data, size);
  }
  bool contains(const std::string& fragment)
  {
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto& row : lines)
      if (row.find(fragment) != std::string::npos)
        return true;
    return false;
  }
  ~AsyncDiscoveryTraceCapture() { mupnp_log_set_jsonl_handler(nullptr, nullptr, nullptr, 0, 0); }
};
}

BOOST_AUTO_TEST_CASE(DiscoveryFetchWorkersAllowFastDeviceWhileSlowPeerWaits)
{
  FetchServer slow;
  FetchServer fast(false, "uuid:fast-root");
  fast.release();
  AsyncDiscoveryTraceCapture log;
  std::unique_ptr<mUpnpControlPoint, decltype(&mupnp_controlpoint_delete)> cp(mupnp_controlpoint_new(), mupnp_controlpoint_delete);
  BOOST_REQUIRE(cp);
  BOOST_REQUIRE(mupnp_controlpoint_startdiscoveryworkers(cp.get()));
  BOOST_REQUIRE_EQUAL(mupnp_log_set_jsonl_handler(AsyncDiscoveryTraceCapture::append, &log, nullptr, SEV_INFO, 1), 1);
  const auto scan = mupnp_controlpoint_begindiagnosticscan(cp.get());

  {
    FetchPacket first(slow.url());
    mupnp_controlpoint_acceptssdp(cp.get(), first.packet, true);
  } // Borrowed receive packet is gone while the HTTP job is still outstanding.
  waitForRequest(slow);
  FetchPacket duplicate(slow.url(), "uuid:fetch-child");
  mupnp_controlpoint_acceptssdp(cp.get(), duplicate.packet, false);
  {
    FetchPacket second(fast.url(), "uuid:fast-root");
    mupnp_controlpoint_acceptssdp(cp.get(), second.packet, false);
  }
  BOOST_CHECK(waitForDiscoveryDevice(cp.get(), "uuid:fast-root"));
  BOOST_CHECK_EQUAL(fast.requests.load(), 1);
  BOOST_CHECK_EQUAL(slow.requests.load(), 1);

  FetchPacket removal(slow.url());
  mupnp_controlpoint_removedevicebyssdppacket(cp.get(), removal.packet);
  // The response is released only after byebye; it must not publish.
  slow.release();
  for (int n = 0; n < 200 && !log.contains(R"("reason":"superseded")"); ++n)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  BOOST_CHECK(log.contains(R"("reason":"superseded")"));
  mupnp_controlpoint_lock(cp.get());
  BOOST_CHECK(mupnp_controlpoint_getdevicebyudn(cp.get(), "uuid:fetch-root") == nullptr);
  mupnp_controlpoint_unlock(cp.get());
  mupnp_controlpoint_enddiagnosticscan(cp.get(), scan);
  BOOST_CHECK(mupnp_controlpoint_stop(cp.get()));
  BOOST_CHECK_EQUAL(slow.requests.load(), 1);
  bool sawNotify = false;
  bool sawReply = false;
  bool sawDuplicate = false;
  bool sawRegistration = false;
  for (const auto& row : log.lines) {
    sawNotify |= row.find(R"("origin":"notify")") != std::string::npos;
    sawReply |= row.find(R"("origin":"search_response")") != std::string::npos;
    sawDuplicate |= row.find("duplicate_pending") != std::string::npos;
    if (row.find(R"("outcome":"registered")") != std::string::npos) {
      BOOST_CHECK(!sawRegistration);
      sawRegistration = true;
    }
    BOOST_CHECK(row.find("127.0.0.1") == std::string::npos);
    BOOST_CHECK(row.find("uuid:") == std::string::npos);
  }
  BOOST_CHECK(sawNotify);
  BOOST_CHECK(sawReply);
  BOOST_CHECK(sawDuplicate);
  BOOST_CHECK(sawRegistration); // Exactly the fast device registered.
}

BOOST_AUTO_TEST_CASE(DiscoveryFetchWorkersKeepNewestEndpointAfterSlowOldLocation)
{
  FetchServer oldEndpoint;
  FetchServer newEndpoint;
  FetchServer unrelated(false, "uuid:unrelated-root");
  newEndpoint.release();
  unrelated.release();
  std::unique_ptr<mUpnpControlPoint, decltype(&mupnp_controlpoint_delete)> cp(mupnp_controlpoint_new(), mupnp_controlpoint_delete);
  BOOST_REQUIRE(cp);
  BOOST_REQUIRE(mupnp_controlpoint_startdiscoveryworkers(cp.get()));
  FetchPacket oldPacket(oldEndpoint.url());
  mupnp_controlpoint_acceptssdp(cp.get(), oldPacket.packet, true);
  waitForRequest(oldEndpoint);
  FetchPacket newPacket(newEndpoint.url());
  mupnp_controlpoint_acceptssdp(cp.get(), newPacket.packet, true);
  FetchPacket unrelatedPacket(unrelated.url(), "uuid:unrelated-root");
  mupnp_controlpoint_acceptssdp(cp.get(), unrelatedPacket.packet, false);
  BOOST_CHECK(waitForDiscoveryDevice(cp.get(), "uuid:unrelated-root"));
  BOOST_CHECK_EQUAL(newEndpoint.requests.load(), 0);
  oldEndpoint.release();
  waitForRequest(newEndpoint);
  BOOST_CHECK(waitForDiscoveryDevice(cp.get(), "uuid:fetch-root"));
  mupnp_controlpoint_lock(cp.get());
  auto* retained = mupnp_controlpoint_getdevicebyudn(cp.get(), "uuid:fetch-root");
  std::string location = retained ? mupnp_ssdp_packet_getlocation(mupnp_device_getssdppacket(retained)) : "";
  mupnp_controlpoint_unlock(cp.get());
  BOOST_CHECK_EQUAL(location, newEndpoint.url());
}

BOOST_AUTO_TEST_CASE(DiscoveryFetchWorkersCachedRefreshDoesNotUndoAlternate)
{
  FetchServer cachedEndpoint;
  FetchServer alternate;
  cachedEndpoint.release();
  std::unique_ptr<mUpnpControlPoint, decltype(&mupnp_controlpoint_delete)> cp(mupnp_controlpoint_new(), mupnp_controlpoint_delete);
  BOOST_REQUIRE(cp);
  FetchPacket cachedPacket(cachedEndpoint.url());
  mupnp_controlpoint_adddevicebyssdppacket(cp.get(), cachedPacket.packet);
  BOOST_REQUIRE_EQUAL(cachedEndpoint.requests.load(), 1);
  BOOST_REQUIRE(waitForDiscoveryDevice(cp.get(), "uuid:fetch-root"));
  BOOST_REQUIRE(mupnp_controlpoint_startdiscoveryworkers(cp.get()));
  FetchPacket alternatePacket(alternate.url());
  mupnp_controlpoint_acceptssdp(cp.get(), alternatePacket.packet, true);
  waitForRequest(alternate);
  mupnp_controlpoint_acceptssdp(cp.get(), cachedPacket.packet, false);
  alternate.release();

  std::string location;
  for (int n = 0; n < 200; ++n) {
    mupnp_controlpoint_lock(cp.get());
    auto* device = mupnp_controlpoint_getdevicebyudn(cp.get(), "uuid:fetch-root");
    if (device)
      location = mupnp_ssdp_packet_getlocation(mupnp_device_getssdppacket(device));
    mupnp_controlpoint_unlock(cp.get());
    if (location == alternate.url())
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  BOOST_CHECK_EQUAL(location, alternate.url());
  BOOST_CHECK_EQUAL(cachedEndpoint.requests.load(), 1);
}

BOOST_AUTO_TEST_CASE(DiscoveryFetchWorkersCancelWhileSocketReadStalls)
{
  FetchServer slow;
  std::unique_ptr<mUpnpControlPoint, decltype(&mupnp_controlpoint_delete)> cp(mupnp_controlpoint_new(), mupnp_controlpoint_delete);
  BOOST_REQUIRE(cp);
  BOOST_REQUIRE(mupnp_controlpoint_startdiscoveryworkers(cp.get()));
  FetchPacket packet(slow.url());
  mupnp_controlpoint_acceptssdp(cp.get(), packet.packet, true);
  waitForRequest(slow);
  FetchTask<bool> stop(slow, [&cp] { return mupnp_controlpoint_stop(cp.get()); });
  const auto completed = stop.wait_for(std::chrono::seconds(2));
  BOOST_CHECK(completed == std::future_status::ready);
  if (completed != std::future_status::ready)
    slow.release();
  BOOST_CHECK(stop.get());
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp.get()), 0);
}
#endif

BOOST_AUTO_TEST_CASE(DiscoveryFetchDoesNotLockCacheAndDeduplicates)
{
  FetchServer server;
  auto cp = mupnp_controlpoint_new();
  FetchPacket packet(server.url());
  FetchTask<void> fetch(server, [cp, &packet] { mupnp_controlpoint_adddevicebyssdppacket(cp, packet.packet); });
  waitForRequest(server);
  FetchTask<int> cacheRead(server, [cp] {
    mupnp_controlpoint_lock(cp);
    int count = mupnp_controlpoint_getndevices(cp);
    mupnp_controlpoint_unlock(cp);
    return count;
  });
  auto ready = cacheRead.wait_for(std::chrono::milliseconds(250));
  BOOST_CHECK(ready == std::future_status::ready);
  if (ready != std::future_status::ready)
    server.release();
  BOOST_CHECK_EQUAL(cacheRead.get(), 0);
  FetchPacket duplicate(server.url(), "uuid:fetch-child");
  mupnp_controlpoint_adddevicebyssdppacket(cp, duplicate.packet);
  BOOST_CHECK_EQUAL(server.requests.load(), 1);
  server.release();
  fetch.get();
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp), 1);
  mupnp_controlpoint_adddevicebyssdppacket(cp, duplicate.packet);
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp), 1);
  BOOST_CHECK_EQUAL(server.requests.load(), 1);
  BOOST_CHECK(mupnp_controlpoint_getdevicebyudn(cp, "uuid:fetch-child") != nullptr);
  mupnp_controlpoint_delete(cp);
}
BOOST_AUTO_TEST_CASE(DiscoveryFetchByebyeDiscardsPendingCandidate)
{
  FetchServer server;
  auto cp = mupnp_controlpoint_new();
  FetchPacket packet(server.url());
  FetchTask<void> fetch(server, [cp, &packet] { mupnp_controlpoint_adddevicebyssdppacket(cp, packet.packet); });
  waitForRequest(server);
  mupnp_controlpoint_removedevicebyssdppacket(cp, packet.packet);
  server.release();
  fetch.get();
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp), 0);
  mupnp_controlpoint_adddevicebyssdppacket(cp, packet.packet);
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp), 1);
  BOOST_CHECK_EQUAL(server.requests.load(), 2);
  mupnp_controlpoint_delete(cp);
}
BOOST_AUTO_TEST_CASE(DiscoveryFetchStopJoinsAndRejectsPublication)
{
  FetchServer server;
  auto cp = mupnp_controlpoint_new();
  FetchPacket packet(server.url());
  FetchTask<void> fetch(server, [cp, &packet] { mupnp_controlpoint_adddevicebyssdppacket(cp, packet.packet); });
  waitForRequest(server);
  FetchTask<void> stop(server, [cp] { mupnp_controlpoint_stop(cp); });
  BOOST_CHECK(stop.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout);
  server.release();
  fetch.get();
  stop.get();
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp), 0);
  mupnp_controlpoint_adddevicebyssdppacket(cp, packet.packet);
  BOOST_CHECK_EQUAL(server.requests.load(), 1);
  mupnp_controlpoint_delete(cp);
}
BOOST_AUTO_TEST_CASE(DiscoveryFetchAlternateLocationPreservesOwnedTree)
{
  FetchServer server;
  auto cp = mupnp_controlpoint_new();
  auto cached = mupnp_device_new();
  BOOST_REQUIRE(mupnp_device_parsedescription(cached, description, strlen(description)));
  FetchPacket original("http://127.0.0.1:1/old.xml");
  mupnp_device_setssdppacket(cached, original.packet);
  mupnp_controlpoint_adddevice(cp, cached);
  auto child = mupnp_controlpoint_getdevicebyudn(cp, "uuid:fetch-child");
  FetchPacket alternate(server.url(), "uuid:fetch-child");
  FetchTask<void> fetch(server, [cp, &alternate] { mupnp_controlpoint_adddevicebyssdppacket(cp, alternate.packet); });
  waitForRequest(server);
  FetchTask<bool> read(server, [cp, cached] {
    mupnp_controlpoint_lock(cp);
    bool retained = mupnp_controlpoint_getdevicebyudn(cp, "uuid:fetch-root") == cached;
    mupnp_controlpoint_unlock(cp);
    return retained;
  });
  auto ready = read.wait_for(std::chrono::milliseconds(250));
  BOOST_CHECK(ready == std::future_status::ready);
  if (ready != std::future_status::ready)
    server.release();
  BOOST_CHECK(read.get());
  server.release();
  fetch.get();
  BOOST_CHECK(mupnp_controlpoint_getdevicebyudn(cp, "uuid:fetch-root") == cached);
  BOOST_CHECK(mupnp_controlpoint_getdevicebyudn(cp, "uuid:fetch-child") == child);
  BOOST_CHECK_EQUAL(std::string(mupnp_ssdp_packet_getlocation(mupnp_device_getssdppacket(cached))), server.url());
  FetchPacket failed("http://127.0.0.1:1/unreachable.xml");
  mupnp_controlpoint_adddevicebyssdppacket(cp, failed.packet);
  BOOST_CHECK_EQUAL(std::string(mupnp_ssdp_packet_getlocation(mupnp_device_getssdppacket(cached))), server.url());
  mupnp_controlpoint_delete(cp);
}
BOOST_AUTO_TEST_CASE(DiscoveryFetchOlderLocationCannotReplaceNewerRoot)
{
  FetchServer slow;
  FetchServer newer;
  newer.release();
  auto cp = mupnp_controlpoint_new();
  auto cached = mupnp_device_new();
  BOOST_REQUIRE(mupnp_device_parsedescription(cached, description, strlen(description)));
  FetchPacket original("http://127.0.0.1:1/old.xml");
  mupnp_device_setssdppacket(cached, original.packet);
  mupnp_controlpoint_adddevice(cp, cached);
  FetchPacket first(slow.url());
  FetchTask<void> fetch(slow, [cp, &first] { mupnp_controlpoint_adddevicebyssdppacket(cp, first.packet); });
  waitForRequest(slow);
  FetchPacket second(newer.url(), "uuid:fetch-child");
  FetchTask<void> update(slow, [cp, &second] { mupnp_controlpoint_adddevicebyssdppacket(cp, second.packet); });
  /* Native HTTP can finish the second request while the first stalls. Curl's
     existing persistent-connection mutex serializes HTTP, so release the
     first response after giving the newer reservation time to enter. */
  update.wait_for(std::chrono::milliseconds(250));
  slow.release();
  fetch.get();
  update.get();
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp), 1);
  BOOST_CHECK_EQUAL(std::string(mupnp_ssdp_packet_getlocation(mupnp_device_getssdppacket(cached))), newer.url());
  mupnp_controlpoint_delete(cp);
}
BOOST_AUTO_TEST_CASE(DiscoveryFetchRejectsUnrelatedDescription)
{
  FetchServer server;
  server.release();
  auto cp = mupnp_controlpoint_new();
  FetchPacket packet(server.url(), "uuid:unrelated");
  mupnp_controlpoint_adddevicebyssdppacket(cp, packet.packet);
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp), 0);
  mupnp_controlpoint_delete(cp);
}
struct FetchWorkerState {
  mUpnpControlPoint* cp;
  mUpnpSSDPPacket* packet;
};
static void fetchWorker(mUpnpThread* thread)
{
  auto state = static_cast<FetchWorkerState*>(mupnp_thread_getuserdata(thread));
  mupnp_controlpoint_adddevicebyssdppacket(state->cp, state->packet);
}
BOOST_AUTO_TEST_CASE(DiscoveryFetchCooperativeCancellationAndRetry)
{
  FetchServer server;
  auto cp = mupnp_controlpoint_new();
  FetchPacket packet(server.url());
  FetchWorkerState state { cp, packet.packet };
  auto thread = mupnp_thread_new();
  mupnp_thread_setuserdata(thread, &state);
  mupnp_thread_setaction(thread, fetchWorker);
  BOOST_REQUIRE(mupnp_thread_start(thread));
  waitForRequest(server);
  auto start = std::chrono::steady_clock::now();
  BOOST_CHECK(mupnp_thread_stop(thread));
  BOOST_CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(3));
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp), 0);
  mupnp_thread_delete(thread);
  server.release();
  mupnp_controlpoint_adddevicebyssdppacket(cp, packet.packet);
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(cp), 1);
  BOOST_CHECK_EQUAL(server.requests.load(), 2);
  mupnp_controlpoint_delete(cp);
}

#ifndef MUPNP_OPTIMIZED_CP_MODE
namespace {
class LogFixtureFile {
public:
  LogFixtureFile()
  {
    // mkdtemp atomically creates a private (0700) directory.
    if (!mkdtemp(&directory.front()))
      throw std::system_error(errno, std::generic_category(), "create private JSONL fixture directory");
    std::memcpy(&filename.front(), directory.data(), directory.size());
  }

  ~LogFixtureFile()
  {
    unlink(filename.c_str());
    rmdir(directory.c_str());
  }

  LogFixtureFile(const LogFixtureFile&) = delete;
  LogFixtureFile& operator=(const LogFixtureFile&) = delete;

  char* path() { return &filename.front(); }

private:
  static std::string directoryTemplate()
  {
    // Use this test's working directory only after checking that other
    // users cannot replace the per-run directory being created in it.
    struct stat info {};
    if (stat(".", &info) != 0 || !S_ISDIR(info.st_mode) || info.st_uid != geteuid()
        || (info.st_mode & (S_IWGRP | S_IWOTH)) != 0)
      throw std::system_error(std::make_error_code(std::errc::permission_denied),
          "JSONL fixture requires a user-owned, non-publicly-writable working directory");
    return "mupnp-jsonl-XXXXXX";
  }

  std::string directory = directoryTemplate();
  std::string filename = directory + "/capture.jsonl";
};

struct LogRegistrationCleanup {
  LogRegistrationCleanup() = default;
  LogRegistrationCleanup(const LogRegistrationCleanup&) = delete;
  LogRegistrationCleanup& operator=(const LogRegistrationCleanup&) = delete;

  ~LogRegistrationCleanup()
  {
    mupnp_log_clear_targets();
    mupnp_log_set_jsonl_handler(nullptr, nullptr, nullptr, 0, 0);
  }
};

struct LogCapture {
  std::vector<std::string> lines;
  int released = 0;
  bool clearFromCallback = false;
  void append(const char* line, std::size_t size)
  {
    lines.emplace_back(line, size);
    if (clearFromCallback) {
      mupnp_log_set_jsonl_handler(nullptr, nullptr, nullptr, 0, 0);
      BOOST_CHECK_EQUAL(released, 0);
      mupnp_log_info("nested logger event");
    }
  }

  int install(int severity, bool shareSafeOnly)
  {
    return mupnp_log_set_jsonl_handler(appendFromC, this, releaseFromC, severity, shareSafeOnly);
  }

private:
  // Context is deduced from the C callback signature; the rest of the
  // fixture works with LogCapture rather than an untyped context pointer.
  template <typename Context>
  static void appendFromC(const char* line, std::size_t size, Context* context)
  {
    static_cast<LogCapture*>(context)->append(line, size);
  }

  template <typename Context>
  static void releaseFromC(Context* context)
  {
    static_cast<LogCapture*>(context)->released++;
  }
};
}

BOOST_AUTO_TEST_CASE(LoggerRuntimeJSONLFiltersAndReentrantRemoval)
{
  LogCapture capture;
  int evaluated = 0;
  mupnp_log_debug("%d", ++evaluated);
  BOOST_CHECK_EQUAL(evaluated, 0);
  LogFixtureFile logfile;
  LogRegistrationCleanup cleanup;
  BOOST_REQUIRE_EQUAL(mupnp_log_add_target(logfile.path(), SEV_DEBUG_L1), 1);
  BOOST_REQUIRE_EQUAL(mupnp_log_add_target(logfile.path(), SEV_DEBUG_L1), 1);
  BOOST_REQUIRE_EQUAL(capture.install(SEV_DEBUG_L1, false), 1);
  mupnp_log_info("ineligible");
  mupnp_log_debug("%d%c%c%c%c", ++evaluated, 10, 34, 255, 0);
  BOOST_CHECK_EQUAL(evaluated, 1);
  mupnp_log_clear_targets();
  std::ifstream file(logfile.path());
  BOOST_REQUIRE(file.is_open());
  const std::string contents { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
  BOOST_REQUIRE_EQUAL(capture.lines.size(), 1u);
  BOOST_CHECK_EQUAL(capture.lines[0], contents);
  BOOST_CHECK(capture.lines[0].find("\\u000a") != std::string::npos);
  BOOST_CHECK(capture.lines[0].find("\\ufffd") != std::string::npos);
  BOOST_CHECK(capture.lines[0].find("\\u0000") != std::string::npos);

  std::array<char, 7> standardOut {{ 's', 't', 'd', 'o', 'u', 't', '\0' }};
  std::array<char, 7> standardError {{ 's', 't', 'd', 'e', 'r', 'r', '\0' }};
  BOOST_CHECK_EQUAL(mupnp_log_add_target(standardOut.data(), SEV_ERROR), 1);
  BOOST_CHECK_EQUAL(mupnp_log_add_target(standardError.data(), SEV_WARNING), 1);
  mupnp_log_clear_targets();
  BOOST_CHECK_EQUAL(fcntl(STDOUT_FILENO, F_GETFD) >= 0, true);
  BOOST_CHECK_EQUAL(fcntl(STDERR_FILENO, F_GETFD) >= 0, true);

  capture.clearFromCallback = true;
  mupnp_log_debug("clear");
  BOOST_CHECK_EQUAL(capture.released, 1);
  mupnp_log_debug("%d", ++evaluated);
  BOOST_CHECK_EQUAL(evaluated, 1);
}

BOOST_AUTO_TEST_CASE(SsdpTransportSummaryClosesOnlyCurrentScan)
{
  LogCapture capture;
  LogRegistrationCleanup cleanup;
  auto cp = mupnp_controlpoint_new();
  BOOST_REQUIRE(cp);
  BOOST_REQUIRE_EQUAL(capture.install(SEV_INFO, true), 1);
  const auto old = mupnp_controlpoint_begindiagnosticscan(cp);
  const auto active = mupnp_controlpoint_begindiagnosticscan(cp);
  mupnp_controlpoint_enddiagnosticscan(cp, old);
  BOOST_CHECK(capture.lines.empty());

  // Empty response-server list: user requested a search but it cannot send.
  mupnp_controlpoint_search(cp, "ssdp:all");
  mupnp_controlpoint_enddiagnosticscan(cp, active);
  mupnp_controlpoint_enddiagnosticscan(cp, active);
  BOOST_REQUIRE_EQUAL(capture.lines.size(), 1u);
  const auto& summary = capture.lines.front();
  BOOST_CHECK(summary.find(R"("event":"ssdp_transport_summary")") != std::string::npos);
  BOOST_CHECK(summary.find(R"("scan":)" + std::to_string(active)) != std::string::npos);
  BOOST_CHECK(summary.find(R"("scope":)" + std::to_string(mupnp_controlpoint_getdiagnosticscope(cp))) != std::string::npos);
  BOOST_CHECK(summary.find(R"("listener_state":"not_started")") != std::string::npos);
  BOOST_CHECK(summary.find(R"("search_calls":1)") != std::string::npos);
  BOOST_CHECK(summary.find(R"("send_attempted":0)") != std::string::npos);
  BOOST_CHECK(summary.find(R"("responses_observed":0)") != std::string::npos);
  BOOST_CHECK(summary.find("ssdp:all") == std::string::npos);
  mupnp_controlpoint_delete(cp);
}

BOOST_AUTO_TEST_CASE(SsdpTransportCountsLoopbackSocketOperations)
{
  auto* receiver = mupnp_httpu_socket_new();
  BOOST_REQUIRE(receiver);
  const char loopback[] = "127.0.0.1";
  const int receiverFd = socket(AF_INET, SOCK_DGRAM, 0);
  BOOST_REQUIRE(receiverFd >= 0);
  mupnp_socket_setid(receiver, receiverFd);
  BOOST_REQUIRE_EQUAL(mupnp_socket_getid(receiver), receiverFd);
  sockaddr_in address {};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  BOOST_REQUIRE(bind(receiverFd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
  socklen_t addressSize = sizeof(address);
  BOOST_REQUIRE(getsockname(receiverFd, reinterpret_cast<sockaddr*>(&address), &addressSize) == 0);

  auto* sender = mupnp_httpu_socket_new();
  BOOST_REQUIRE(sender);
  const char body[] = "HTTP/1.1 200 OK\r\nST: upnp:rootdevice\r\n\r\n";
  mUpnpSsdpSendCounters counts {};
  BOOST_CHECK_EQUAL(mupnp_socket_sendto_observed(sender, loopback, ntohs(address.sin_port), nullptr, 0, &counts), 0u);
  BOOST_CHECK_EQUAL(counts.attempted, 0u);
  BOOST_REQUIRE_EQUAL(mupnp_socket_sendto_observed(sender, loopback, ntohs(address.sin_port), body, sizeof(body) - 1, &counts), sizeof(body) - 1);
  BOOST_CHECK_EQUAL(counts.attempted, 1u);
  BOOST_CHECK_EQUAL(counts.succeeded, 1u);
  BOOST_CHECK_EQUAL(counts.failed, 0u);

  auto* packet = mupnp_ssdp_packet_new();
  BOOST_REQUIRE(packet);
  unsigned datagrams = 0;
  auto observer = [](void* context, int kind) {
    if (kind == MUPNP_SSDP_DIAGNOSTIC_DATAGRAM)
      ++*static_cast<unsigned*>(context);
  };
  BOOST_CHECK_EQUAL(mupnp_httpu_socket_recv_observed(receiver, packet, observer, &datagrams), sizeof(body) - 1);
  BOOST_CHECK_EQUAL(datagrams, 1u);
  mupnp_ssdp_packet_delete(packet);
  mupnp_httpu_socket_delete(sender);
  mupnp_httpu_socket_delete(receiver);
}

BOOST_AUTO_TEST_CASE(DiscoveryJSONLRedactsAndCorrelatesScan)
{
  LogCapture capture;
  auto cp = mupnp_controlpoint_new();
  BOOST_REQUIRE(cp);
  auto first = mupnp_controlpoint_begindiagnosticscan(cp);
  BOOST_REQUIRE_EQUAL(capture.install(SEV_ALL, true), 1);
  mupnp_log_info("private fixture must never enter share-safe diagnostics");
  FetchServer server;
  FetchPacket packet(server.url());
  FetchTask<void> work(server, [cp, &packet] { mupnp_controlpoint_adddevicebyssdppacket(cp, packet.packet); });
  waitForRequest(server);
  auto second = mupnp_controlpoint_begindiagnosticscan(cp);
  BOOST_CHECK_NE(first, second);
  mupnp_controlpoint_enddiagnosticscan(cp, first);
  server.release();
  work.get();
  // Same cached object refreshes without new HTTP on the new scan.
  mupnp_controlpoint_adddevicebyssdppacket(cp, packet.packet);
  mupnp_log_set_jsonl_handler(nullptr, nullptr, nullptr, 0, 0);
  BOOST_CHECK_EQUAL(capture.released, 1);
  BOOST_REQUIRE_EQUAL(capture.lines.size(), 5u);
  std::string candidate;
  for (size_t i = 0; i < capture.lines.size(); ++i) {
    const auto& record = capture.lines[i];
    BOOST_CHECK(record.find(R"("scan":)" + std::to_string(i < 3 ? first : second)) != std::string::npos);
    BOOST_CHECK(record.find(R"("scope":)" + std::to_string(mupnp_controlpoint_getdiagnosticscope(cp))) != std::string::npos);
    BOOST_CHECK(record.find("127.0.0.1") == std::string::npos);
    BOOST_CHECK(record.find("fetch-root") == std::string::npos);
    BOOST_CHECK(record.find("Loopback") == std::string::npos);
    auto pos = record.find(R"("candidate":)");
    BOOST_REQUIRE(pos != std::string::npos);
    auto id = record.substr(pos, record.find(',', pos) - pos);
    if (i == 0 || i == 3) candidate = id;
    else BOOST_CHECK_EQUAL(id, candidate);
  }
  BOOST_CHECK(capture.lines[0].find("ssdp_ingress") != std::string::npos);
  BOOST_CHECK(capture.lines[1].find(R"("http_status":200)") != std::string::npos);
  BOOST_CHECK(capture.lines[2].find(R"("outcome":"registered")") != std::string::npos);
  BOOST_CHECK(capture.lines[4].find(R"("outcome":"existing")") != std::string::npos);
  BOOST_CHECK_EQUAL(server.requests.load(), 1);
  mupnp_controlpoint_delete(cp);
}

BOOST_AUTO_TEST_CASE(ServiceReportsLastSCPDFetchWithoutChangingParsing)
{
  FetchServer server(true);
  server.release();
  auto service = mupnp_service_new();
  BOOST_REQUIRE(service);
  BOOST_CHECK_EQUAL(mupnp_service_getscpdfetchresult(service).outcome, MUPNP_SCPD_FETCH_NOT_ATTEMPTED);
  BOOST_CHECK(!mupnp_service_parsedescriptionurl(service, nullptr));
  BOOST_CHECK_EQUAL(mupnp_service_getscpdfetchresult(service).outcome, MUPNP_SCPD_FETCH_UNAVAILABLE_URL);
  struct Case { const char* target; mUpnpScpdFetchOutcome outcome; int status; bool parsed; };
  for (auto test : { Case{"/missing-scpd.xml", MUPNP_SCPD_FETCH_HTTP_FAILURE, 404, false},
                     Case{"/broken.xml", MUPNP_SCPD_FETCH_PARSE_FAILURE, 200, false},
                     Case{"/incomplete-scpd.xml", MUPNP_SCPD_FETCH_TRANSPORT_FAILURE, 0, false},
                     Case{"/empty-scpd.xml", MUPNP_SCPD_FETCH_PARSED, 200, true} }) {
    auto url = mupnp_net_uri_resolvereference(server.url(test.target).c_str(), nullptr);
    BOOST_REQUIRE(url);
    BOOST_CHECK_EQUAL(mupnp_service_parsedescriptionurl(service, url), test.parsed);
    mupnp_net_url_delete(url);
    auto result = mupnp_service_getscpdfetchresult(service);
    BOOST_CHECK_EQUAL(result.outcome, test.outcome);
    BOOST_CHECK_EQUAL(result.httpStatus, test.status);
    BOOST_CHECK(!mupnp_service_getactions(service));
  }
  BOOST_CHECK_EQUAL(server.requests.load(), 4);
  mupnp_service_delete(service);
}

BOOST_AUTO_TEST_CASE(DiscoveryFetchRetainsDeviceWithOnlyVerifiedSCPDsWhenEnabled)
{
  FetchServer server(true);
  server.release();
  FetchPacket packet(server.url("/device/root/description.xml?old=1"));
  auto strict = mupnp_controlpoint_new();
  mupnp_controlpoint_adddevicebyssdppacket(strict, packet.packet);
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(strict), 0);
  BOOST_CHECK_EQUAL(server.requests.load(), 2);
  mupnp_controlpoint_delete(strict);

  auto partial = mupnp_controlpoint_new();
  mupnp_controlpoint_setretaindeviceonscpdfailure(partial, true);
  mupnp_controlpoint_adddevicebyssdppacket(partial, packet.packet);
  auto device = mupnp_controlpoint_getdevicebyudn(partial, "uuid:fetch-root");
  BOOST_REQUIRE(device);
  auto broken = mupnp_device_getservicebytype(device, "urn:example:test:service:Broken:1");
  auto working = mupnp_device_getservicebytype(device, "urn:example:test:service:Working:1");
  BOOST_REQUIRE(broken);
  BOOST_REQUIRE(working);
  BOOST_CHECK_EQUAL(mupnp_service_getscpdfetchresult(broken).outcome, MUPNP_SCPD_FETCH_PARSE_FAILURE);
  BOOST_CHECK_EQUAL(mupnp_service_getscpdfetchresult(broken).httpStatus, 200);
  BOOST_CHECK_EQUAL(mupnp_service_getscpdfetchresult(working).outcome, MUPNP_SCPD_FETCH_PARSED);

  BOOST_CHECK(!mupnp_service_getscpdnode(broken));
  BOOST_CHECK(!mupnp_service_getactionbyname(broken, "MustNotExpose"));
  BOOST_CHECK(mupnp_service_getactionbyname(working, "GetExample"));
  BOOST_CHECK_EQUAL(server.requests.load(), 5);
  BOOST_CHECK_EQUAL(server.resolvedServiceGets.load(), 1);
  // Inspect resolved control/event targets without sending either kind of request.
  mUpnpNetURL* control = mupnp_service_getcontrolurl(working);
  BOOST_REQUIRE(control);
  BOOST_CHECK(mupnp_streq(mupnp_net_url_getrequest(control), "/control/allowed?arg=a%2Fb"));
  mupnp_net_url_delete(control);
  mUpnpNetURL* event = mupnp_service_geteventsuburl(working);
  BOOST_REQUIRE(event);
  BOOST_CHECK(mupnp_streq(mupnp_net_url_getrequest(event), "/device/root/description.xml?subscribe=1"));
  mupnp_net_url_delete(event);
  FetchPacket mismatch(server.url("/device/root/description.xml?old=1"), "uuid:wrong");
  mupnp_controlpoint_adddevicebyssdppacket(partial, mismatch.packet);
  BOOST_CHECK(!mupnp_controlpoint_getdevicebyudn(partial, "uuid:wrong"));
  BOOST_CHECK_EQUAL(mupnp_controlpoint_getndevices(partial), 1);
  mupnp_controlpoint_delete(partial);
}
#endif

#endif
