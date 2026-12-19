/******************************************************************
 *
 * mUPnP for C
 *
 * This is licensed under BSD-style license, see file COPYING.
 *
 ******************************************************************/

#ifndef MUPNP_LIST_INTERNAL_H
#define MUPNP_LIST_INTERNAL_H

#include <mupnp/util/list.h>

/* These helpers require the caller to own or synchronize the list.
 * Append transfers a detached node only on success; it does not allocate,
 * call application callbacks, or change either input on failure. */
static inline bool mupnp_list_header_is_ready(const mUpnpList* head)
{
  return head && head->headFlag && head->prev && head->next
      && head->prev->next == head && head->next->prev == head;
}

static inline bool mupnp_list_append_detached(mUpnpList* head, mUpnpList* node)
{
  if (!mupnp_list_header_is_ready(head) || !node || node->headFlag
      || node->prev != node || node->next != node)
    return false;

  mUpnpList* tail = head->prev;
  node->prev = tail;
  node->next = head;
  tail->next = node;
  head->prev = node;
  return true;
}

#endif
