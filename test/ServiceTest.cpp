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

#include <boost/test/unit_test.hpp>

#include <mupnp/upnp.h>

////////////////////////////////////////
// testDevice`
////////////////////////////////////////

extern "C" {
mUpnpNetURL* mupnp_service_mangleabsoluteurl(const char* serviceURLStr, const char* baseURLStr, const char* locationURLStr);
}

BOOST_AUTO_TEST_CASE(ServiceAbsoluteURL)
{
  mUpnpNetURL* url;
  const char* urlStr;

  /********************************************************************************
   * O:serviceURLStr ?:baseURLStr ?:locationURLStr
   ********************************************************************************/

  /* O:serviceURLStr -:baseURLStr -:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("http://192.168.0.1:80/serviceURL", NULL, NULL);
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.1:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* O:serviceURLStr O:baseURLStr -:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("http://192.168.0.1:80/serviceURL", "http://192.168.0.2:80/", NULL);
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.1:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* O:serviceURLStr -:baseURLStr O:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("http://192.168.0.1:80/serviceURL", NULL, "http://192.168.0.3:80/");
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.1:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* O:serviceURLStr O:baseURLStr O:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("http://192.168.0.1:80/serviceURL", "http://192.168.0.2:80/", "http://192.168.0.3:80/");
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.1:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /********************************************************************************
   * X:serviceURLStr X:baseURLStr X:locationURLStr
   ********************************************************************************/

  /* O:serviceURLStr X:baseURLStr X:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("/serviceURL", NULL, NULL);
  urlStr = mupnp_net_url_getvalue(url);
  // FIXME
  // BOOST_REQUIRE(strcmp(urlStr, "/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /********************************************************************************
   * X:serviceURLStr O:baseURLStr -:locationURLStr (CASE01)
   ********************************************************************************/

  /* X:serviceURLStr O:baseURLStr -:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("/serviceURL", "http://192.168.0.2:80/", NULL);
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.2:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* X:serviceURLStr O:baseURLStr -:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("serviceURL", "http://192.168.0.2:80", NULL);
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.2:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* X:serviceURLStr O:baseURLStr -:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("serviceURL", "http://192.168.0.2:80/", NULL);
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.2:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* X:serviceURLStr O:baseURLStr -:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("/serviceURL", "http://192.168.0.2:80", NULL);
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.2:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /********************************************************************************
   * X:serviceURLStr O:baseURLStr -:locationURLStr (CASE02)
   ********************************************************************************/

  /* X:serviceURLStr O:baseURLStr -:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("/serviceURL", "http://192.168.0.2:80/device/", NULL);
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.2:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* X:serviceURLStr O:baseURLStr -:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("serviceURL", "http://192.168.0.2:80/device/", NULL);
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.2:80/device/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /********************************************************************************
   * X:serviceURLStr -:baseURLStr O:locationURLStr (CASE01)
   ********************************************************************************/

  /* X:serviceURLStr -:baseURLStr O:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("/serviceURL", NULL, "http://192.168.0.3:80/");
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.3:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* X:serviceURLStr -:baseURLStr O:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("serviceURL", NULL, "http://192.168.0.3:80");
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.3:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* X:serviceURLStr -:baseURLStr O:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("serviceURL", NULL, "http://192.168.0.3:80/");
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.3:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* X:serviceURLStr -:baseURLStr O:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("/serviceURL", NULL, "http://192.168.0.3:80");
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.3:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /********************************************************************************
   * X:serviceURLStr -:baseURLStr O:locationURLStr (CASE02)
   ********************************************************************************/

  /* X:serviceURLStr -:baseURLStr O:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("/serviceURL", NULL, "http://192.168.0.3:80/device/");
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.3:80/serviceURL") == 0);
  mupnp_net_url_delete(url);

  /* X:serviceURLStr -:baseURLStr O:locationURLStr */
  url = mupnp_service_mangleabsoluteurl("serviceURL", NULL, "http://192.168.0.3:80/device/");
  urlStr = mupnp_net_url_getvalue(url);
  BOOST_REQUIRE(strcmp(urlStr, "http://192.168.0.3:80/device/serviceURL") == 0);
  mupnp_net_url_delete(url);
}

BOOST_AUTO_TEST_CASE(ServiceReferenceResolution)
{
  const char* location = "http://device.example:8080/a/b/description.xml?old=1#old";
  const char* base = "http://base.example:8090/install/meta/";
  struct Case {
    const char* ref;
    const char* urlBase;
    const char* location;
    const char* host;
    int port;
    const char* request;
  };
  const Case cases[] = {
    { "service.xml", nullptr, location, "device.example", 8080, "/a/b/service.xml" },
    { "/service.xml", nullptr, location, "device.example", 8080, "/service.xml" },
    { "./svc.xml", nullptr, location, "device.example", 8080, "/a/b/svc.xml" },
    { "../svc.xml", nullptr, location, "device.example", 8080, "/a/svc.xml" },
    { "?q=1", nullptr, location, "device.example", 8080, "/a/b/description.xml?q=1" },
    { "service.xml", base, location, "base.example", 8090, "/install/meta/service.xml" },
    { "/control", base, location, "base.example", 8090, "/control" },
    { "./control", base, location, "base.example", 8090, "/install/meta/control" },
    { "../event", base, location, "base.example", 8090, "/install/event" },
    { "service.xml", "http://base.example:8090/install/meta", location, "base.example", 8090, "/install/service.xml" },
    { "service.xml", "http://base.example:8090", location, "base.example", 8090, "/service.xml" },
    { "//other.example:8100/svc.xml", base, location, "other.example", 8100, "/svc.xml" },
    { "http://other.example:8100/svc.xml", base, location, "other.example", 8100, "/svc.xml" },
    { "/abc?new=x%2Fy", base, location, "base.example", 8090, "/abc?new=x%2Fy" },
    { "/some/file.xml", nullptr, location, "device.example", 8080, "/some/file.xml" },
    { "/index.xml", nullptr, "http://device.example:8080", "device.example", 8080, "/index.xml" },
    { "service.xml", nullptr, "http://device.example:8080/a/b/", "device.example", 8080, "/a/b/service.xml" },
  };

  for (const auto& test : cases) {
    BOOST_TEST_CONTEXT(test.ref << " base " << (test.urlBase ? test.urlBase : "(none)"))
    {
      mUpnpNetURL* url = mupnp_service_mangleabsoluteurl(test.ref, test.urlBase, test.location);
      BOOST_REQUIRE(url != nullptr);
      BOOST_CHECK(mupnp_streq(mupnp_net_url_gethost(url), test.host));
      BOOST_CHECK_EQUAL(mupnp_net_url_getport(url), test.port);
      BOOST_CHECK(mupnp_streq(mupnp_net_url_getrequest(url), test.request));
      mupnp_net_url_delete(url);
    }
  }
}

BOOST_AUTO_TEST_CASE(ServiceReferencePreservesURIParts)
{
  const char* base = "http://a:80/b/c/d;p?q";
  struct Case {
    const char* ref;
    const char* request;
    const char* fragment;
  };
  const Case cases[] = {
    { "", "/b/c/d;p?q", nullptr },
    { "#s", "/b/c/d;p?q", "s" },
    { "?", "/b/c/d;p?", nullptr },
    { "#", "/b/c/d;p?q", "" },
    { "g#s", "/b/c/g", "s" },
    { "g?y/./x#s/../t", "/b/c/g?y/./x", "s/../t" },
    { ".", "/b/c/", nullptr },
    { "..", "/b/", nullptr },
    { "../../../g", "/g", nullptr },
    { "/./g", "/g", nullptr },
    { "/../g", "/g", nullptr },
    { "/a//b/../g", "/a//g", nullptr },
    { "/a//b/..", "/a//", nullptr },
    { "/a//.././b/.?q=../x", "/a/b/?q=../x", nullptr },
    { "/%2e/%2E%2E/x%2Fy", "/%2e/%2E%2E/x%2Fy", nullptr },
    { "/a%40b/@x?q=someone@example.example", "/a%40b/@x?q=someone@example.example", nullptr },
    { "http://a:80", "/", nullptr },
    { "http://a:80?query", "/?query", nullptr },
  };
  for (const auto& test : cases) {
    BOOST_TEST_CONTEXT(test.ref)
    {
      mUpnpNetURL* url = mupnp_net_uri_resolvereference(test.ref, base);
      BOOST_REQUIRE(url);
      BOOST_CHECK(mupnp_streq(mupnp_net_url_gethost(url), "a"));
      BOOST_CHECK(mupnp_streq(mupnp_net_url_getrequest(url), test.request));
      const char* fragment = mupnp_net_url_getfragment(url);
      if (test.fragment)
        BOOST_CHECK(fragment && mupnp_streq(fragment, test.fragment));
      else
        BOOST_CHECK(fragment == nullptr);
      mupnp_net_url_delete(url);
    }
  }

  mUpnpNetURL* url = mupnp_service_mangleabsoluteurl("//[fe80::1%252]:8888/a/../svc?#tag", nullptr, base);
  BOOST_REQUIRE(url);
  BOOST_CHECK(mupnp_streq(mupnp_net_url_gethost(url), "fe80::1%2"));
  BOOST_CHECK_EQUAL(mupnp_net_url_getport(url), 8888);
  BOOST_CHECK(mupnp_streq(mupnp_net_url_getpath(url), "/svc"));
  BOOST_CHECK(mupnp_streq(mupnp_net_url_getrequest(url), "/svc?"));
  BOOST_CHECK(mupnp_streq(mupnp_net_url_getvalue(url), "http://[fe80::1%252]:8888/svc?#tag"));
  mupnp_net_url_delete(url);

  url = mupnp_service_mangleabsoluteurl("HTTP://[2001:db8::1]/svc", nullptr, nullptr);
  BOOST_REQUIRE(url);
  BOOST_CHECK(mupnp_streq(mupnp_net_url_getprotocol(url), "http"));
  BOOST_CHECK(mupnp_streq(mupnp_net_url_gethost(url), "2001:db8::1"));
  BOOST_CHECK_EQUAL(mupnp_net_url_getport(url), 80);
  mupnp_net_url_delete(url);

  url = mupnp_service_mangleabsoluteurl("http://[::1]:8080/svc", nullptr, nullptr);
  BOOST_REQUIRE(url);
  BOOST_CHECK(mupnp_streq(mupnp_net_url_gethost(url), "::1"));
  BOOST_CHECK(mupnp_streq(mupnp_net_url_getvalue(url), "http://[::1]:8080/svc"));
  mupnp_net_url_delete(url);

  url = mupnp_net_uri_resolvereference("service", "http://test%40name:value%3A@example.example:80/dir/base");
  BOOST_REQUIRE(url);
  BOOST_CHECK(mupnp_streq(mupnp_net_url_getrequest(url), "/dir/service"));
  BOOST_CHECK(mupnp_streq(mupnp_net_url_getvalue(url), "http://test%40name:value%3A@example.example:80/dir/service"));
  mupnp_net_url_delete(url);

  BOOST_CHECK(mupnp_service_mangleabsoluteurl("svc", "not-a-base", base) == nullptr);
  BOOST_CHECK(mupnp_service_mangleabsoluteurl("//", nullptr, base) == nullptr);
  BOOST_CHECK(mupnp_service_mangleabsoluteurl("http://a:65536/svc", nullptr, base) == nullptr);
}
