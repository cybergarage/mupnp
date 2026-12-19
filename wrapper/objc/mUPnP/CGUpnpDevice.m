/******************************************************************
 *
 * mUPnP for ObjC
 *
 * Copyright (C) Satoshi Konno 2008
 *
 * This is licensed under BSD-style license, see file COPYING.
 *
 ******************************************************************/

#include <mupnp/device.h>
#include <mupnp/icon.h>
#include <mupnp/service.h>
#include <mupnp/statevariable.h>

#import <Foundation/NSData.h>

#import "CGUpnpAction.h"
#import "CGUpnpDevice.h"
#import "CGUpnpIcon.h"
#import "CGUpnpService.h"

static bool cg_upnp_device_action_listener(mUpnpAction* action);

/* Returns the UTF-8 bytes of a description string, or nil for nil, empty,
 * non-string or non-UTF-8-convertible input. The byte length (not the UTF-16
 * NSString length) is what the native XML parser expects. */
static NSData* cg_upnp_device_description_bytes(NSString* xmlDesc)
{
  if (![xmlDesc isKindOfClass:[NSString class]])
    return nil;
  NSData* bytes = [xmlDesc dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
  if ([bytes length] == 0)
    return nil;
  return bytes;
}

/* Description parsing only builds local trees; this never fetches URLs. */
static BOOL cg_upnp_copy_discovery_details(mUpnpDevice* dst, mUpnpDevice* src)
{
  mupnp_device_setssdppacket(dst, mupnp_device_getssdppacket(src));
  mupnp_device_setdescriptionuri(dst, mupnp_device_getdescriptionuri(src));
  mUpnpService* sourceService = mupnp_device_getservices(src);
  mUpnpService* targetService = mupnp_device_getservices(dst);
  while (sourceService && targetService) {
    mupnp_service_setscpdfetchresult(targetService, mupnp_service_getscpdfetchresult(sourceService));
    mUpnpXmlNode* scpd = mupnp_service_getscpdnode(sourceService);
    if (scpd) {
      mUpnpString* xml = mupnp_string_new();
      const char* text = mupnp_xml_node_tostring(scpd, true, xml);
      BOOL copied = mupnp_service_parsedescription(targetService, text, mupnp_strlen(text));
      mupnp_string_delete(xml);
      if (!copied)
        return NO;
    }
    for (mUpnpStateVariable* source = mupnp_service_getstatevariables(sourceService); source; source = mupnp_statevariable_next(source)) {
      mUpnpStateVariable* target = mupnp_service_getstatevariablebyname(targetService, mupnp_statevariable_getname(source));
      if (target)
        mupnp_statevariable_setvalue(target, mupnp_statevariable_getvalue(source));
    }
    sourceService = mupnp_service_next(sourceService);
    targetService = mupnp_service_next(targetService);
  }
  if (sourceService || targetService)
    return NO;
  mUpnpDevice* sourceChild = mupnp_device_getdevices(src);
  mUpnpDevice* targetChild = mupnp_device_getdevices(dst);
  while (sourceChild && targetChild) {
    if (!cg_upnp_copy_discovery_details(targetChild, sourceChild))
      return NO;
    sourceChild = mupnp_device_next(sourceChild);
    targetChild = mupnp_device_next(targetChild);
  }
  return !sourceChild && !targetChild;
}

#if defined(MUPNP_OBJC_TEST_HOOKS)
/* Test-only injection points for allocation-failure and ownership tests.
 * They are compiled only when MUPNP_OBJC_TEST_HOOKS is defined. */
mUpnpDevice* (*cg_upnp_test_device_new)(void) = NULL;
void (*cg_upnp_test_device_delete)(mUpnpDevice*) = NULL;
#define CG_UPNP_DEVICE_NEW() (cg_upnp_test_device_new ? cg_upnp_test_device_new() : mupnp_device_new())
#define CG_UPNP_DEVICE_DELETE(dev) (cg_upnp_test_device_delete ? cg_upnp_test_device_delete(dev) : mupnp_device_delete(dev))
#else
#define CG_UPNP_DEVICE_NEW() mupnp_device_new()
#define CG_UPNP_DEVICE_DELETE(dev) mupnp_device_delete(dev)
#endif

@implementation CGUpnpDevice

@synthesize cObject;
@synthesize cObjectOwner;
@synthesize delegate;

- (id)init
{
  if ((self = [super init]) == nil)
    return nil;
  cObject = CG_UPNP_DEVICE_NEW();
  if (!cObject) {
    [self release];
    return nil;
  }
  isCObjectCreated = YES;
  mupnp_device_setuserdata(cObject, self);
  mupnp_device_setactionlistener(cObject, cg_upnp_device_action_listener);
  return self;
}

- (id)initWithCObject:(mUpnpDevice*)cobj
{
  if ((self = [super init]) == nil)
    return nil;
  cObject = cobj;
  isCObjectCreated = NO;
  return self;
}

- (id)initWithDeviceSnapshot:(mUpnpDevice*)cobj
{
  if ((self = [super init]) == nil)
    return nil;
  cObject = CG_UPNP_DEVICE_NEW();
  isCObjectCreated = YES;
  mUpnpString* xml = mupnp_string_new();
  mUpnpXmlNode* root = cobj ? mupnp_device_getrootnode(cobj) : NULL;
  const char* text = root ? mupnp_xml_node_tostring(root, true, xml) : NULL;
  BOOL copied = cObject && text && mupnp_device_parsedescription(cObject, text, mupnp_strlen(text))
      && cg_upnp_copy_discovery_details(cObject, cobj);
  mupnp_string_delete(xml);
  if (!copied) {
    [self release];
    return nil;
  }
  return self;
}

- (id)initWithXMLDescription:(NSString*)xmlDesc
{
  if ((self = [self init]) == nil)
    return nil;
  /* -dealloc releases the native device created by -init exactly once. */
  if (![self parseXMLDescription:xmlDesc]) {
    [self release];
    return nil;
  }
  return self;
}

- (BOOL)parseXMLDescription:(NSString*)xmlDesc;
{
  if (!cObject)
    return NO;
  NSData* bytes = cg_upnp_device_description_bytes(xmlDesc);
  if (!bytes)
    return NO;
  return mupnp_device_parsedescription(cObject, (const char*)[bytes bytes], [bytes length]);
}

- (void)dealloc
{
  if (isCObjectCreated && cObject) {
    CG_UPNP_DEVICE_DELETE(cObject);
    cObject = NULL;
  }
  [cObjectOwner release];
  [super dealloc];
}

- (NSString*)friendlyName
{
  if (!cObject)
    return nil;
  const char* name = mupnp_device_getfriendlyname(cObject);
  if (name) {
    return [NSString stringWithUTF8String:name];
  }
  return nil;
}

- (NSString*)deviceType
{
  if (!cObject)
    return nil;
  const char* deviceTypeCstring = mupnp_device_getdevicetype(cObject);
  if (deviceTypeCstring) {
    return [NSString stringWithUTF8String:deviceTypeCstring];
  }
  return nil;
}

- (NSString*)udn
{
  if (!cObject)
    return nil;
  const char* udnCstring = mupnp_device_getudn(cObject);
  if (udnCstring) {
    return [NSString stringWithUTF8String:udnCstring];
  }
  return nil;
}

- (NSString*)manufacturer
{
  if (!cObject)
    return nil;
  const char* manufacturerCstring = mupnp_device_getmanufacturer(cObject);
  if (manufacturerCstring) {
    return [NSString stringWithUTF8String:manufacturerCstring];
  }
  return nil;
}

- (NSString*)modelNumber
{
  if (!cObject)
    return nil;
  const char* modelNumberCstring = mupnp_device_getmodelnumber(cObject);
  if (modelNumberCstring) {
    return [NSString stringWithUTF8String:modelNumberCstring];
  }
  return nil;
}

- (NSString*)modelName
{
  if (!cObject)
    return nil;
  const char* modelNameCstring = mupnp_device_getmodelname(cObject);
  if (modelNameCstring) {
    return [NSString stringWithUTF8String:modelNameCstring];
  }
  return nil;
}

- (NSString*)urlBase
{
  if (!cObject)
    return nil;
  const char* cUrlBase = mupnp_device_geturlbase(cObject);
  if (!cUrlBase)
    return [NSString string];
  return [[[NSString alloc] initWithUTF8String:cUrlBase] autorelease];
}

- (NSString*)descriptionURL;
{
  if (!cObject)
    return nil;
  const char* cDescrUrl = mupnp_device_getdescriptionuri(cObject);
  if (!cDescrUrl)
    return [NSString string];
  return [[[NSString alloc] initWithUTF8String:cDescrUrl] autorelease];
}

- (NSString*)locationURL;
{
  if (!cObject)
    return nil;
  const char* cLocationUrl = mupnp_device_getlocationfromssdppacket(cObject);
  if (!cLocationUrl)
    return [NSString string];
  return [[[NSString alloc] initWithUTF8String:cLocationUrl] autorelease];
}

- (NSString*)presentationURL;
{
  if (!cObject)
    return nil;
  const char* cPresentatilnURL = mupnp_device_getpresentationurl(cObject);
  if (!cPresentatilnURL)
    return [NSString string];
  return [[[NSString alloc] initWithUTF8String:cPresentatilnURL] autorelease];
}

- (void)setDeviceType:(NSString*)aType
{
  if (!cObject)
    return;
  mupnp_device_setdevicetype(cObject, (char*)[aType UTF8String]);
}

- (void)setFriendlyName:(NSString*)aName
{
  if (!cObject)
    return;
  mupnp_device_setfriendlyname(cObject, (char*)[aName UTF8String]);
}

- (void)setUdn:(NSString*)aUdn
{
  if (!cObject)
    return;
  mupnp_device_setudn(cObject, (char*)[aUdn UTF8String]);
}

- (BOOL)isDeviceType:(NSString*)aType
{
  return [aType isEqualToString:[self deviceType]];
}

- (BOOL)isUDN:(NSString*)aUDN
{
  return [aUDN isEqualToString:[self udn]];
}

- (BOOL)isFriendlyName:(NSString*)aFriendlyName
{
  return [aFriendlyName isEqualToString:[self friendlyName]];
}

- (NSArray*)services
{
  if (!cObject)
    return [NSArray array];
  NSMutableArray* serviceArray = [NSMutableArray array];
  mUpnpService* cService;
  for (cService = mupnp_device_getservices(cObject); cService; cService = mupnp_service_next(cService)) {
    CGUpnpService* service = [[[CGUpnpService alloc] initWithCObject:(void*)cService] autorelease];
    service.cObjectOwner = self;
    [serviceArray addObject:service];
  }
  return serviceArray;
}

- (NSArray<CGUpnpDevice*>*)embeddedDevices
{
  NSMutableArray* children = [NSMutableArray array];
  for (mUpnpDevice* child = cObject ? mupnp_device_getdevices(cObject) : NULL; child; child = mupnp_device_next(child)) {
    CGUpnpDevice* wrapper = [[[CGUpnpDevice alloc] initWithCObject:child] autorelease];
    wrapper.cObjectOwner = self;
    [children addObject:wrapper];
  }
  return [NSArray arrayWithArray:children];
}

- (NSString*)rootUDN
{
  const char* udn = cObject ? mupnp_device_getudn(mupnp_device_getrootdevice(cObject)) : NULL;
  return udn ? [NSString stringWithUTF8String:udn] : nil;
}

- (CGUpnpService*)getOwnedServiceForID:(NSString*)serviceId
{
  return [self getServiceForID:serviceId owningDeviceUDN:[self udn]];
}

- (CGUpnpService*)getServiceForID:(NSString*)serviceId owningDeviceUDN:(NSString*)ownerUDN
{
  if (![serviceId isKindOfClass:[NSString class]] || ![ownerUDN isKindOfClass:[NSString class]])
    return nil;
  mUpnpService* native = mupnp_device_getservicebyownerudn(cObject, [ownerUDN UTF8String], [serviceId UTF8String]);
  if (!native)
    return nil;
  CGUpnpService* wrapper = [[[CGUpnpService alloc] initWithCObject:native] autorelease];
  wrapper.cObjectOwner = self;
  return wrapper;
}

- (CGUpnpService*)getServiceForID:(NSString*)serviceId
{
  if (!cObject)
    return nil;
  mUpnpService* foundService = mupnp_device_getservicebyserviceid(cObject, (char*)[serviceId UTF8String]);
  if (!foundService)
    return nil;
  CGUpnpService* service = [[[CGUpnpService alloc] initWithCObject:(void*)foundService] autorelease];
  service.cObjectOwner = self;
  return service;
}

- (CGUpnpService*)getServiceForType:(NSString*)serviceType
{
  if (!cObject)
    return nil;
  mUpnpService* foundService = mupnp_device_getservicebytype(cObject, (char*)[serviceType UTF8String]);
  if (!foundService)
    return nil;
  CGUpnpService* service = [[[CGUpnpService alloc] initWithCObject:(void*)foundService] autorelease];
  service.cObjectOwner = self;
  return service;
}

- (NSArray*)icons
{
  if (!cObject)
    return [NSArray array];
  NSMutableArray* iconArray = [NSMutableArray array];
  mUpnpIcon* cIcon;
  for (cIcon = mupnp_device_geticons(cObject); cIcon; cIcon = mupnp_icon_next(cIcon)) {
    CGUpnpIcon* icon = [[CGUpnpIcon alloc] initWithCObject:(void*)cIcon];
    icon.cObjectOwner = self;
    [iconArray addObject:icon];
    [icon release];
  }
  return iconArray;
}

- (BOOL)start
{
  if (!cObject)
    return NO;
  return mupnp_device_start(cObject);
}

- (BOOL)stop
{
  if (!cObject)
    return NO;
  return mupnp_device_stop(cObject);
}

- (BOOL)isRunning
{
  if (!cObject)
    return NO;
  return mupnp_device_isrunning(cObject);
}

/**
 * Announce the device.
 *
 * @return YES if the device is started normally, otherwise NO.
 */
- (BOOL)announce;
{
  if (!cObject)
    return NO;
  mupnp_device_announce(cObject);
  return TRUE;
}

- (void)setUserData:(void*)aUserData
{
  if (!cObject)
    return;
  mupnp_device_setuserdata(cObject, aUserData);
}

- (void*)userData
{
  if (!cObject)
    return NULL;
  return mupnp_device_getuserdata(cObject);
}

- (NSString*)ipaddress
{
  if (!cObject)
    return nil;

  NSString* ipaddr = nil;

  char* locationStr = (char*)mupnp_device_getlocationfromssdppacket(cObject);
  if (0 < mupnp_strlen(locationStr)) {
    mUpnpNetURL* url = mupnp_net_url_new();
    mupnp_net_url_set(url, locationStr);
    ipaddr = [[[NSString alloc] initWithUTF8String:mupnp_net_url_gethost(url)] autorelease];
    mupnp_net_url_delete(url);
  }

  return ipaddr;
}

- (CGUpnpIcon*)smallestIcon
{
  if (!cObject)
    return nil;
  mUpnpIcon* cIcon = mupnp_device_getsmallesticon(cObject);
  if (!cIcon)
    return nil;
  CGUpnpIcon* icon = [[[CGUpnpIcon alloc] initWithCObject:(void*)cIcon] autorelease];
  icon.cObjectOwner = self;
  return icon;
}

- (CGUpnpIcon*)smallestIconWithMimeType:(NSString*)mimeType;
{
  if (!cObject)
    return nil;
  mUpnpIcon* cIcon = mupnp_device_getsmallesticonbymimetype(cObject, (char*)[mimeType UTF8String]);
  if (!cIcon)
    return nil;
  CGUpnpIcon* icon = [[[CGUpnpIcon alloc] initWithCObject:(void*)cIcon] autorelease];
  icon.cObjectOwner = self;
  return icon;
}

- (NSString*)absoluteIconUrl:(CGUpnpIcon*)anIcon
{
  if (!cObject)
    return nil;
  mUpnpString* url = mupnp_string_new();
  if (!mupnp_device_getabsoluteiconurl(cObject, [anIcon cObject], url)) {
    mupnp_string_delete(url);
    return nil;
  }
  NSString* urlStr = [NSString stringWithUTF8String:mupnp_string_getvalue(url)];
  mupnp_string_delete(url);
  return urlStr;
}

@end

static bool cg_upnp_device_action_listener(mUpnpAction* cUpnpAction)
{
  if (!cUpnpAction)
    return NO;

  mUpnpService* cUpnpService = mupnp_action_getservice(cUpnpAction);
  if (!cUpnpService)
    return NO;

  mUpnpDevice* cUpnpDevice = mupnp_service_getdevice(cUpnpService);
  if (!cUpnpDevice)
    return NO;

  CGUpnpDevice* upnpDevice = mupnp_device_getuserdata(cUpnpDevice);
  if (upnpDevice == nil)
    return NO;

  if ([[upnpDevice delegate] respondsToSelector:@selector(device:service:actionReceived:)]) {
    CGUpnpService* upnpService = [[CGUpnpService alloc] initWithCObject:(void*)cUpnpService];
    CGUpnpAction* upnpAction = [[CGUpnpAction alloc] initWithCObject:(void*)cUpnpAction];
    BOOL doActionResult = [[upnpDevice delegate] device:upnpDevice service:upnpService actionReceived:upnpAction];
    [upnpAction release];
    [upnpService release];
    return doActionResult;
  }

  return YES;
}
