# Programming Guide for Objective-C

This document describes how to use the mUPnP for Objective-C to create your UPnP™ devices and control points.

## 1 Introduction

UPnP™\*[^1] architecture is based on open networking to enable discovery and control of networked devices and services, such as media servers and players at home.

UPnP™ architecture is based on many standard protocols, such as GENA, SSDP, SOAP, HTTPU and HTTP. Therefore you have to understand and implement these protocols to create your devices of UPnP™.

mUPnP for Objective-C is a development package for UPnP™ developers on macOS and iOS. The mUPnP controls these protocols automatically, and supports to create your control points quickly.

Please see the following site and documents to know about UPnP™ in more detail.

| Document                                               | URL                                                                       |
|----------------------------------------------------------|---------------------------------------------------------------------------|
| UPnP™ Forum                                            | http://www.upnp.org/                                                      |
| Universal Plug and Play Device Architecture            | http://www.upnp.org/download/UPnPDA10_20000613.htm                        |
| Universal Plug and Play Vendor\'s Implementation Guide | http://www.upnp.org/download/UPnP_Vendor_Implementation_Guide_Jan2001.htm |

## 2 Setup

### 2.1 System Requirement

The Xcode projects target macOS 12.0 or later and iOS 15.0 or later. The wrapper sources in `wrapper/objc/mUPnP` use manual reference counting (MRC); the Xcode project compiles them with `-fno-objc-arc`, so add the same flag when you build them in an ARC target.

### 2.2 Building

Build the framework with `wrapper/objc/xcode/mUPnP4ObjC.xcodeproj`. The project builds the C library through `lib/macosx/xcode/libmupnp.xcodeproj` and links it into the `mUPnP4ObjC` framework. To use the sources directly, add `wrapper/objc/mUPnP/*.m` to your target and add `include` and `wrapper/objc` to the header search paths.

The `mUPnP4ObjCTests` target contains XCTest cases for the wrapper. `test/security/verify-macos.py` builds the wrapper with ASan/UBSan and runs the Objective-C lifetime and API regressions together with the C test suite.

## 3 Control Point

### 3.1 Class Overview

The following static structure diagram is related classes of mUPnP to create your control point of UPnP™. The control point has some root devices in the UPnP™ network.

![](img/mupnp-objc-ctrlpoint-class-overview.png)

### 3.2 Initiating

To create a UPnP™ control point, create a instance of CGUpnpControlPoint class. The new instance is activated automatically using CGUpnpControlPoint::start, and `init` returns nil when the control point cannot be created or started. Use CGUpnpControlPoint::search or searchWithST to find the devices in the local network.

`search` sends an M-SEARCH request with the search target `upnp:rootdevice`; use `searchWithST:` with `ssdp:all` or another target to search for other devices. The methods return once the request has been sent and do not wait for responses (unless the wrapper is compiled with `CG_UPNPCONTROLPOINT_ENABLE_SEARCH_SLEEP`, which waits for `ssdpSearchMX` seconds). Found devices are reported asynchronously through the `CGUpnpControlPointDelegate` methods and are returned by `devices` afterwards.

```
#import <mUPnP/CGUpnp.h>
......
CGUpnpControlPoint *ctrlPoint = [[CGUpnpControlPoint alloc] init];
......
[ctrlPoint search];
```

On iOS, the application that uses the control point needs a `NSLocalNetworkUsageDescription` entry, and sending SSDP multicast requires the multicast networking entitlement. Configure them in the application; the framework does not change entitlements or signing settings.

### 3.3 Root Devices

Use CGUpnpControlPoint:devices to get the all root devices which the control point found. The method returns a NSArray object which has the devices as instances of CGUpnpDevice. Each device is an independent snapshot taken when the method is called; it keeps its description after the device leaves the network, and it is not updated by later discovery or events.

```
#import <mUPnP/CGUpnp.h>
......
CGUpnpControlPoint *ctrlPoint = [[CGUpnpControlPoint alloc] init];
......
[ctrlPoint search];
// Wait for responses, for example in the delegate callbacks.

NSArray *devArray = [ctrlPoint devices];
for (CGUpnpDevice *dev in devArray)
    NSLog(@"%@", [dev friendlyName]);
```

### 3.4 Control

The control point can send action or query control messages to the discovered devices. To send the action control message, use CGUpnpAction:setArgumentValue:forName and CGUpnpAction:post, or CGUpnpAction:postWithArguments. You should set the action values to the all input arguments, and the output argument values is ignored if you set. The following sample posts a action control request that sets a new time, and output the response result.

```
CGUpnpDevice *clockDev = .....
CGUpnpService *timeService = [clockDev getServiceForType:@"urn:schemas-upnp-org:service:xxxxx:1"];
CGUpnpAction *setTimeAct = [timeService getActionForName:@"SetTime"];

NSString *currTime = ......
[setTimeAct setArgumentValue:currTime forName:@"NewTime"];
if ([setTimeAct post]) {
    NSDictionary *args = [setTimeAct arguments];
    for (NSString *name in args)
        NSLog(@"%@ = %@", name, [args objectForKey:name]);
}
else {
    NSLog(@"UPnP status code = %ld", (long)[setTimeAct statusCode]);
}
```

`postWithArguments:` checks every entry before it changes any argument or sends the request. It returns NO without sending anything when a key is not an argument name of the action, or when a key or value is not an `NSString`. Arguments that are not in the dictionary keep their current values.

```
if (![setTimeAct postWithArguments:@{ @"NewTime" : currTime }])
    NSLog(@"SetTime failed");
```

Similarly, to send the query control message, use CGUpnpStateVariable::query. The following sample posts a query control request, and output the return value.

```
CGUpnpDevice *clockDev = ......
CGUpnpService *timeService = [clockDev getServiceForType:@"urn:schemas-upnp-org:service:xxxxx:1"];
CGUpnpStateVariable *timeStateVar = [timeService getStateVariableForName:@"Time"];
if ([timeStateVar query])
    NSLog(@"%@ = %@", [timeStateVar name], [timeStateVar value]);
```

The SDK reports the result of each request but does not ask the user for confirmation or retry requests automatically. Applications that control real devices are responsible for confirming operations and for deciding whether to resend them.

### 3.5 Descriptions

CGUpnpDevice:parseXMLDescription and CGUpnpService:parseXMLDescription pass the description to the parser as UTF-8 bytes, so names that contain Japanese text or emoji are kept. They return NO without changing the receiver for nil, empty or non-UTF-8 input. When the XML itself is rejected, they return NO after the previous description has been cleared; do not use service, action or state variable objects obtained from the receiver before the failed call.


## Swift framework consumers

The Xcode framework exports its Objective-C headers and the `mUPnP4ObjC`
Clang module. Objective-C framework consumers use
`#import <mUPnP4ObjC/CGUpnp.h>` (the previous umbrella referenced a different
framework name). Swift consumers can now use:

```swift
import mUPnP4ObjC
func inspect(_ device: CGUpnpDevice) { _ = device }
```

Build the shared `mUPnP4ObjC` scheme with an explicit SDK. The scheme includes
only local XML XCTest fixtures. For a Mac test run:

```sh
xcodebuild -project wrapper/objc/xcode/mUPnP4ObjC.xcodeproj \
  -scheme mUPnP4ObjC -sdk macosx -destination 'platform=macOS' \
  -derivedDataPath /tmp/mupnp-mac CODE_SIGNING_ALLOWED=NO test
```

Validated on Apple silicon with Xcode 27: unsigned macOS and generic Simulator
builds, Swift consumer imports on both platforms, six Mac XCTest regressions,
and `python3 test/security/verify-macos.py /tmp/mupnp-sanitizers` (ASan/UBSan
Objective-C and C fixtures). This is not leak-detector coverage: macOS ASan
has no LeakSanitizer, and the pre-existing C allowedValueList allocation leak
is not fixed or certified by these runs. Any earlier Linux suppression remains
a separate limitation. Failed XML reparse can invalidate child wrappers;
do not keep child wrappers across reparsing their native owner. Async SOAP,
NSError reporting and broader GENA/lifecycle changes remain separate work.
No network discovery or physical control was exercised by the Swift imports.

### Runtime JSONL logging and share-safe discovery

Logging is off without a registered target. Build-time `CLOG_DEBUG*` flags no
longer control logging. Choose severity masks at runtime. Existing C
`mupnp_log_add_target` still accepts stdout, stderr, or a file path; it
deduplicates targets and clearing closes only owned files. Ordinary JSONL may
contain app-provided data and is not suitable for sharing. Its messages escape
quotes, newlines, control bytes and invalid UTF-8. The old separator is ignored.

The C `mupnp_log_set_jsonl_handler` registers one process-wide callback that
can be replaced or cleared. Both built-in streams and the custom callback use
the same dispatch and JSON framing. The callback runs outside the logger lock;
it must copy or enqueue without waiting, and must not synchronously operate on
the emitting control point. A release hook runs after all in-flight calls
finish. The ObjC `CGUpnpControlPoint.setJSONLDiagnosticHandler` opts in only to
the fixed, share-safe discovery fields, never ordinary text logs. The native
version is available from `diagnosticLibraryVersion`.

A controller has an opaque `diagnosticScope`. Begin/compare-clear a scan
with `beginDiagnosticScan` /`endDiagnosticScan`. Each admitted candidate
keeps its starting scope and scan id through delayed HTTP and terminal
outcomes. Zero scan means no explicit scope began. There are no extra
requests; incomplete transports have no HTTP status, and records contain
no IPs, URLs, payloads, names, or identifiers from devices.

For the active scan only, `endDiagnosticScan` also emits one
`ssdp_transport_summary` synchronously, with `candidate:0` and no
candidate outcome. Keep the handler and scan filter active until the call
returns. `search_calls` counts explicit searches, not automatic interface
refreshes. Available `send_attempted`, `send_succeeded`, and `send_failed`
counters refer to native send operations, including retries; acceptance
by the operating system is not proof of an on-wire datagram. The send
counters can be absent on unsupported backends or when collection ends
mid-search. `responses_observed` counts positive-length receives on this
controller's response sockets before SSDP parsing, not distinct devices
or confirmed replies to a particular search. `listener_state` reports
`ready` when at least one worker entered receive, or `failed`,
`not_started`, or `unknown`. If no controller exists or the summary is
missing, transport evidence is unavailable, not zero.

On POSIX with the native HTTP backend, SSDP receive workers enqueue owned
descriptions rather than waiting on HTTP. A control point runs up to two
background hydration jobs for different devices, with up to 32 queued
candidates. It coalesces duplicates and invalidates obsolete queued/running
work on departure, endpoint replacement, or stop. Device listeners run
after registry changes, on a hydration worker. Raw SSDP listeners remain
on their receive path and should return promptly; they do not imply that
the device has finished hydration. Synchronous C packet injection retains
its prior blocking contract. libcurl and historical non-POSIX/ESP-IDF
builds retain their synchronous path. Shutdown cancels cooperative native
socket waits; operating-system hostname resolution can still delay it.

The existing redacted `ssdp_ingress` row has an optional `origin`:
`notify` for the actual multicast advertisement listener, `search_response`
for the reply-socket listener, and `injected` for the synchronous C API.
This records which listener admitted the packet, not request causality.
The following stages retain that ingress scope/scan, even if queued work
finishes after the diagnostic window closes. Queue saturation is reported
as a skipped candidate with `queue_full`, never as a received device.
