#pragma once
#include <WiFi.h>
enum DNSReplyCode {
  NoError = 0,
  FormError = 1,
  ServerFailure = 2,
  NonExistentDomain = 3,
  NotImplemented = 4,
  Refused = 5,
  YXDomain = 6,
  YXRRSet = 7,
  NXRRSet = 8,
  NotAuth = 9,
  NotZone = 10
};

class DNSServer {
public:
  void start(int, const char *, const IPAddress &) {}
  void start(int, const char *, const char *) {}
  void processNextRequest() {}
  void stop() {}
  void setErrorReplyCode(DNSReplyCode) {}
};
