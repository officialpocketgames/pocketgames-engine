// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 05 item 95: the interfaces a QueryInterface miss line names. Each IID is the header's own
// (__uuidof), so nothing here is typed by hand. It builds wherever those headers do: the PE builds
// (MinGW-w64) and the native host test (this tree's include/native copies).

#pragma once

#include "d3d11_device_log.hpp"

#include "d3d10.h"
#include "d3d11_4.h"
#include "d3d11sdklayers.h"
#include "dxgi1_5.h"

#include <cstring>

namespace dxmt::d11log {

/* A GUID's fields as d3d11_device_log.hpp keeps them */
inline Guid
GuidOf(REFGUID iid) {
  Guid g;
  g.data1 = uint32_t(iid.Data1);
  g.data2 = uint16_t(iid.Data2);
  g.data3 = uint16_t(iid.Data3);
  for (unsigned i = 0; i < 8; i++)
    g.data4[i] = uint8_t(iid.Data4[i]);
  return g;
}

/* The interface's name, or null when it isn't one of these. */
inline const char *
IidName(REFGUID iid) {
  struct Entry {
    GUID iid;
    const char *name;
  };
#define D11LOG_IID(T) {__uuidof(T), #T}
  static const Entry entries[] = {
      D11LOG_IID(IUnknown),
      D11LOG_IID(IDXGIObject),
      D11LOG_IID(IDXGIDeviceSubObject),
      D11LOG_IID(IDXGIKeyedMutex),
      D11LOG_IID(IDXGIResource),
      D11LOG_IID(IDXGIResource1),
      D11LOG_IID(IDXGISurface),
      D11LOG_IID(IDXGISurface1),
      D11LOG_IID(IDXGISurface2),
      D11LOG_IID(IDXGIDevice),
      D11LOG_IID(IDXGIDevice1),
      D11LOG_IID(IDXGIDevice2),
      D11LOG_IID(IDXGIDevice3),
      D11LOG_IID(IDXGIDevice4),
      D11LOG_IID(ID3D11Device),
      D11LOG_IID(ID3D11Device1),
      D11LOG_IID(ID3D11Device2),
      D11LOG_IID(ID3D11Device3),
      D11LOG_IID(ID3D11Device4),
      D11LOG_IID(ID3D11Device5),
      D11LOG_IID(ID3D11DeviceChild),
      D11LOG_IID(ID3D11DeviceContext),
      D11LOG_IID(ID3D11DeviceContext1),
      D11LOG_IID(ID3D11DeviceContext2),
      D11LOG_IID(ID3D11DeviceContext3),
      D11LOG_IID(ID3D11DeviceContext4),
      D11LOG_IID(ID3D11VideoDevice),
      D11LOG_IID(ID3D11VideoDevice1),
      D11LOG_IID(ID3D11VideoContext),
      D11LOG_IID(ID3D11VideoContext1),
      D11LOG_IID(ID3D11VideoContext2),
      D11LOG_IID(ID3D11VideoDecoder),
      D11LOG_IID(ID3D11VideoProcessor),
      /* the two share one IID (the headers declare the same value) */
      {__uuidof(ID3D11Multithread), "ID3D11Multithread (also ID3D10Multithread)"},
      D11LOG_IID(ID3D10Device),
      D11LOG_IID(ID3D10Device1),
      D11LOG_IID(ID3D10Texture2D),
      D11LOG_IID(ID3D11Resource),
      D11LOG_IID(ID3D11Buffer),
      D11LOG_IID(ID3D11Texture1D),
      D11LOG_IID(ID3D11Texture2D),
      D11LOG_IID(ID3D11Texture2D1),
      D11LOG_IID(ID3D11Texture3D),
      D11LOG_IID(ID3D11Fence),
      D11LOG_IID(ID3DDeviceContextState),
      D11LOG_IID(ID3D11Debug),
      D11LOG_IID(ID3D11InfoQueue),
  };
#undef D11LOG_IID
  for (const Entry &e : entries) {
    if (std::memcmp(&e.iid, &iid, sizeof(GUID)) == 0)
      return e.name;
  }
  return nullptr;
}

/* The miss line for `iid` (QueryMissLine). */
inline std::string
QueryMissText(const char *object, unsigned device, REFGUID iid) {
  return QueryMissLine(object, device, IidName(iid), GuidOf(iid));
}

/* A QueryInterface on `object` of device `device` answered E_NOINTERFACE for `iid`: its line once
   per (object, device, interface), among the kind's first kFirstLines (d3d11_device_log.cpp). */
inline void
NoteQueryMiss(const char *object, unsigned device, REFGUID iid) {
  const std::string key = std::string(object) + "\n" + std::to_string(device) + "\n" + GuidText(GuidOf(iid));
  if (ProcessFirstLines().takeDistinct(Kind::QueryMiss, key))
    Write(false, QueryMissText(object, device, iid));
}

} // namespace dxmt::d11log
