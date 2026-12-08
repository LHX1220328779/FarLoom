// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "text.hpp"
#include <xcb/xcb.h>
#include <xcb/xcbext.h>
#include <poll.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace farloom_clipboard {
using Fence=std::function<void(const std::function<void()>&)>;
struct Result {bool ok=false;std::string text,error;};
class X11Clipboard {
  using Clock=std::chrono::steady_clock;
  struct Job {
    bool write=false,finished=false;
    std::string text;
    Fence fence;
    Result result;
    std::mutex mutex;
    std::condition_variable done;
  };
  std::atomic<bool> stopping_{false},available_{false};
  std::mutex mutex_;
  std::shared_ptr<Job> pending_;
  bool started_=false;
  std::thread thread_;
  std::condition_variable initialized_;
  xcb_connection_t* connection_=nullptr;
  xcb_window_t window_=0;
  xcb_atom_t clipboard_=0,utf8_=0,targets_=0,property_=0,textPlain_=0;
  std::string owned_;
  template<class T> std::unique_ptr<T,decltype(&std::free)> reply(unsigned sequence) {
    const auto deadline=Clock::now()+std::chrono::milliseconds(1200);
    void* data=nullptr;xcb_generic_error_t* error=nullptr;
    xcb_flush(connection_);
    while(!stopping_ && !xcb_connection_has_error(connection_) && Clock::now()<deadline) {
      if(xcb_poll_for_reply(connection_,sequence,&data,&error)) {
        if(error){std::free(error);std::free(data);data=nullptr;}break;
      }
      pollfd fd{xcb_get_file_descriptor(connection_),POLLIN,0};poll(&fd,1,10);
    }
    if(!data)xcb_discard_reply(connection_,sequence);
    return {static_cast<T*>(data),&std::free};
  }
  xcb_atom_t atom(const char* name) {
    auto r=reply<xcb_intern_atom_reply_t>(xcb_intern_atom(connection_,0,uint16_t(std::strlen(name)),name).sequence);
    return r?r->atom:0;
  }
  std::optional<xcb_window_t> owner() {
    auto r=reply<xcb_get_selection_owner_reply_t>(xcb_get_selection_owner(connection_,clipboard_).sequence);
    if(!r)return {};
    return r->owner;
  }
  void selection(const xcb_selection_request_event_t& request) {
    xcb_selection_notify_event_t response{};
    response.response_type=XCB_SELECTION_NOTIFY;response.requestor=request.requestor;
    response.selection=request.selection;response.target=request.target;response.time=request.time;
    const auto property=request.property==XCB_NONE?request.target:request.property;
    if(request.selection==clipboard_ && owner()==window_) {
      if(request.target==targets_) {
        const xcb_atom_t choices[]={targets_,utf8_,textPlain_};
        xcb_change_property(connection_,XCB_PROP_MODE_REPLACE,request.requestor,property,XCB_ATOM_ATOM,32,3,choices);
        response.property=property;
      } else if(request.target==utf8_ || request.target==textPlain_) {
        xcb_change_property(connection_,XCB_PROP_MODE_REPLACE,request.requestor,property,request.target,8,uint32_t(owned_.size()),owned_.data());
        response.property=property;
      }
    }
    // XCB errors remain protocol events. A vanished requestor must never
    // invoke Xlib's process-wide fatal BadWindow error handler.
    xcb_send_event(connection_,0,request.requestor,XCB_EVENT_MASK_NO_EVENT,reinterpret_cast<const char*>(&response));xcb_flush(connection_);
  }
  std::unique_ptr<xcb_generic_event_t,decltype(&std::free)> event() {
    auto* e=xcb_poll_for_event(connection_);
    if(!e) {pollfd fd{xcb_get_file_descriptor(connection_),POLLIN,0};poll(&fd,1,50);e=xcb_poll_for_event(connection_);}
    return {e,&std::free};
  }
  void service(const xcb_generic_event_t& e) {
    const auto type=e.response_type&0x7f;
    if(type==XCB_SELECTION_REQUEST)selection(reinterpret_cast<const xcb_selection_request_event_t&>(e));
    if(type==XCB_SELECTION_CLEAR)owned_.clear();
  }
  Result read(const Fence& fence) {
    fence([]{});
    const auto selectionOwner=owner();
    if(!selectionOwner)return {false,"","clipboard_unavailable"};
    if(selectionOwner==XCB_NONE){fence([]{});return {true,"",""};}
    if(selectionOwner==window_){fence([]{});return {true,owned_,""};}
    while(auto* e=xcb_poll_for_event(connection_)){service(*e);std::free(e);}
    xcb_delete_property(connection_,window_,property_);
    fence([&]{xcb_convert_selection(connection_,window_,clipboard_,utf8_,property_,XCB_CURRENT_TIME);xcb_flush(connection_);});
    const auto deadline=Clock::now()+std::chrono::milliseconds(1200);
    while(!stopping_ && !xcb_connection_has_error(connection_) && Clock::now()<deadline) {
      auto e=event();if(!e)continue;
      if((e->response_type&0x7f)!=XCB_SELECTION_NOTIFY){service(*e);continue;}
      const auto& notify=*reinterpret_cast<xcb_selection_notify_event_t*>(e.get());
      if(notify.requestor!=window_ || notify.selection!=clipboard_)continue;
      if(notify.property==XCB_NONE)return {false,"","clipboard_utf8_unavailable"};
      auto r=reply<xcb_get_property_reply_t>(xcb_get_property(connection_,1,window_,property_,XCB_GET_PROPERTY_TYPE_ANY,0,uint32_t(farloom_text::clipboard_limit/4+1)).sequence);
      xcb_delete_property(connection_,window_,property_);xcb_flush(connection_);
      if(!r || r->type!=utf8_ || r->format!=8 || r->bytes_after || r->value_len>farloom_text::clipboard_limit)
        return {false,"","clipboard_text_limit_or_encoding"};
      const std::string text(static_cast<char*>(xcb_get_property_value(r.get())),size_t(xcb_get_property_value_length(r.get())));
      if(!farloom_text::valid(text,farloom_text::clipboard_limit))return {false,"","clipboard_text_limit_or_encoding"};
      fence([]{});return {true,text,""};
    }
    xcb_delete_property(connection_,window_,property_);xcb_flush(connection_);
    return {false,"","clipboard_timeout"};
  }
  Result write(std::string text,const Fence& fence) {
    if(!farloom_text::valid(text,farloom_text::clipboard_limit))return {false,"","clipboard_text_limit_or_encoding"};
    fence([&]{owned_=std::move(text);xcb_set_selection_owner(connection_,window_,clipboard_,XCB_CURRENT_TIME);xcb_flush(connection_);});
    return owner()==window_?Result{true,"",""}:Result{false,"","clipboard_ownership_failed"};
  }
  void run() {
    int screen=0;connection_=xcb_connect(nullptr,&screen);
    if(connection_ && !xcb_connection_has_error(connection_)) {
      auto iter=xcb_setup_roots_iterator(xcb_get_setup(connection_));while(screen-- && iter.rem)xcb_screen_next(&iter);
      if(iter.rem) {
        window_=xcb_generate_id(connection_);
        xcb_create_window(connection_,XCB_COPY_FROM_PARENT,window_,iter.data->root,0,0,1,1,0,XCB_WINDOW_CLASS_INPUT_OUTPUT,iter.data->root_visual,0,nullptr);
        clipboard_=atom("CLIPBOARD");utf8_=atom("UTF8_STRING");targets_=atom("TARGETS");
        property_=atom("FARLOOM_CLIPBOARD_DATA");textPlain_=atom("text/plain;charset=utf-8");
        available_=window_ && clipboard_ && utf8_ && targets_ && property_ && textPlain_;
      }
    }
    {std::lock_guard lock(mutex_);started_=true;}initialized_.notify_all();
    while(available_ && !stopping_ && !xcb_connection_has_error(connection_)) {
      std::shared_ptr<Job> job;{std::lock_guard lock(mutex_);job=std::move(pending_);}
      if(job) {
        Result result;
        try{result=job->write?write(std::move(job->text),job->fence):read(job->fence);}catch(...){result={false,"","session_expired"};}
        {std::lock_guard lock(job->mutex);job->result=std::move(result);job->finished=true;}job->done.notify_one();
      } else {auto e=event();if(e)service(*e);}
    }
    std::shared_ptr<Job> cancelled;{std::lock_guard lock(mutex_);cancelled=std::move(pending_);available_=false;}
    if(cancelled){{std::lock_guard lock(cancelled->mutex);cancelled->result={false,"","clipboard_unavailable"};cancelled->finished=true;}cancelled->done.notify_one();}
    if(connection_){if(window_)xcb_destroy_window(connection_,window_);xcb_disconnect(connection_);}
    connection_=nullptr;window_=0;
  }
public:
  X11Clipboard()=default;
  ~X11Clipboard(){stop();}
  bool available() {
    std::unique_lock lock(mutex_);
    if(stopping_)return false;
    if(!thread_.joinable() && !stopping_)thread_=std::thread([this]{run();});
    initialized_.wait_for(lock,std::chrono::seconds(8),[&]{return started_;});return available_;
  }
  Result request(bool isWrite,std::string text,Fence fence) {
    if(!available())return {false,"","clipboard_unavailable"};
    auto job=std::make_shared<Job>();job->write=isWrite;job->text=std::move(text);job->fence=std::move(fence);
    {std::lock_guard lock(mutex_);if(pending_ || stopping_ || !available_)return {false,"","clipboard_busy"};pending_=job;}
    std::unique_lock lock(job->mutex);job->done.wait(lock,[&]{return job->finished;});return std::move(job->result);
  }
  void stop(){
    stopping_=true;
    std::thread thread;
    {std::lock_guard lock(mutex_);thread=std::move(thread_);}
    if(thread.joinable())thread.join();
  }
};
inline X11Clipboard& clipboard(){static X11Clipboard value;return value;}
}
