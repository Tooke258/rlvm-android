// -*- Mode: C++; tab-width:2; indent-tabs-mode: nil; c-basic-offset: 2 -*-
// vi:tw=80:et:ts=2:sts=2
//
// -----------------------------------------------------------------------
//
// This file is part of RLVM, a RealLive virtual machine clone.
//
// -----------------------------------------------------------------------
//
// Copyright (C) 2007 Elliot Glaysher
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA.
//
// -----------------------------------------------------------------------

// This code is heavily based off Haeleth's O'caml implementation
// (which translates binary GAN files to and from an XML
// representation), found at rldev/src/rlxml/gan.ml.

#include <boost/archive/text_oarchive.hpp>
#include <boost/archive/text_iarchive.hpp>

#include "systems/base/gan_graphics_object_data.h"
#include "systems/base/gan_timing.h"
#include "systems/base/gan_pattern.h"

#include <boost/serialization/export.hpp>
#include <boost/filesystem/fstream.hpp>
#include <iostream>
#include <set>
#include <sstream>
#include <string>

#include "android/app_log.h"
#include <vector>

#include "libreallive/defs.h"
#include "machine/serialization.h"
#include "systems/base/event_system.h"
#include "systems/base/graphics_object.h"
#include "systems/base/graphics_system.h"
#include "systems/base/surface.h"
#include "systems/base/system.h"
#include "utilities/exception.h"
#include "utilities/file.h"

using libreallive::read_i32;
using std::string;
using std::ifstream;
using std::ostringstream;
using std::cerr;
using std::endl;
using std::vector;

namespace fs = boost::filesystem;

// -----------------------------------------------------------------------
// GanGraphicsObjectData
// -----------------------------------------------------------------------

GanGraphicsObjectData::GanGraphicsObjectData(System& system)
    : system_(system),
      current_set_(-1),
      current_frame_(-1),
      time_at_last_frame_change_(0) {}

GanGraphicsObjectData::GanGraphicsObjectData(System& system,
                                             const std::string& gan_file,
                                             const std::string& img_file)
    : system_(system),
      gan_filename_(gan_file),
      img_filename_(img_file),
      current_set_(-1),
      current_frame_(-1),
      time_at_last_frame_change_(0) {
  LoadGANData();
}

GanGraphicsObjectData::~GanGraphicsObjectData() {}

void GanGraphicsObjectData::LoadGANData() {
  image_ = system_.graphics().GetSurfaceNamed(img_filename_);
  image_->EnsureUploaded();

  fs::path gan_file_path = system_.FindFile(gan_filename_, GAN_FILETYPES);
  if (gan_file_path.empty()) {
    ostringstream oss;
    oss << "Could not find GAN file \"" << gan_filename_ << "\".";
    throw rlvm::Exception(oss.str());
  }

  int file_size = 0;
  std::unique_ptr<char[]> gan_data;
  if (LoadFileData(gan_file_path, gan_data, file_size)) {
    ostringstream oss;
    oss << "Could not read the contents of \"" << gan_file_path << "\"";
    throw rlvm::Exception(oss.str());
  }

  TestFileMagic(gan_filename_, gan_data, file_size);
  ReadData(gan_filename_, gan_data, file_size);
}

void GanGraphicsObjectData::TestFileMagic(const std::string& file_name,
                                          std::unique_ptr<char[]>& gan_data,
                                          int file_size) {
  const char* data = gan_data.get();
  int a = read_i32(data);
  int b = read_i32(data + 0x04);
  int c = read_i32(data + 0x08);

  if (a != 10000 || b != 10000 || c != 10100)
    ThrowBadFormat(file_name, "Incorrect GAN file magic");
}

void GanGraphicsObjectData::ReadData(const std::string& file_name,
                                     std::unique_ptr<char[]>& gan_data,
                                     int file_size) {
  const char* data = gan_data.get();
  int file_name_length = read_i32(data + 0xc);
  string raw_file_name = data + 0x10;

  // Strings should be NULL terminated.
  data = data + 0x10 + file_name_length - 1;
  if (*data != 0)
    ThrowBadFormat(file_name, "Incorrect filename length in GAN header");
  data++;

  int twenty_thousand = read_i32(data);
  if (twenty_thousand != 20000)
    ThrowBadFormat(file_name, "Expected start of GAN data section");
  data += 4;

  int number_of_sets = read_i32(data);
  data += 4;

  for (int i = 0; i < number_of_sets; ++i) {
    int start_of_ganset = read_i32(data);
    if (start_of_ganset != 0x7530)
      ThrowBadFormat(file_name, "Expected start of GAN set");

    data += 4;
    int frame_count = read_i32(data);
    if (frame_count < 0)
      ThrowBadFormat(file_name,
                     "Expected animation to contain at least one frame");
    data += 4;

    vector<Frame> animation_set;
    for (int j = 0; j < frame_count; ++j)
      animation_set.push_back(ReadSetFrame(file_name, data));
    animation_sets.push_back(animation_set);
  }
}

GanGraphicsObjectData::Frame GanGraphicsObjectData::ReadSetFrame(
    const std::string& file_name,
    const char*& data) {
  // Tags are optional. Missing offsets must not read stack garbage, and a
  // missing pattern uses the same no-image sentinel as an explicit -1.
  GanGraphicsObjectData::Frame frame{-1, 0, 0, 0, 255, 0};

  int tag = read_i32(data);
  data += 4;
  while (tag != 999999) {
    int value = read_i32(data);
    data += 4;

    switch (tag) {
      case 30100:
        frame.pattern = value;
        break;
      case 30101:
        frame.x = value;
        break;
      case 30102:
        frame.y = value;
        break;
      case 30103:
        frame.time = value;
        break;
      case 30104:
        frame.alpha = value;
        break;
      case 30105:
        frame.other = value;
        break;
      default: {
        ostringstream oss;
        oss << "Unknown GAN frame tag: " << tag;
        ThrowBadFormat(file_name, oss.str());
      }
    }

    tag = read_i32(data);
    data += 4;
  }

  return frame;
}

void GanGraphicsObjectData::ThrowBadFormat(const std::string& file_name,
                                           const std::string& error) {
  ostringstream oss;
  oss << "File \"" << file_name
      << "\" does not appear to be in GAN format: " << error;
  throw rlvm::Exception(oss.str());
}

int GanGraphicsObjectData::FramePattern(int base) const {
  if (!has_pattern_offset_) return base;
  return ResolveGanPattern(base, pattern_offset_, image_ ? image_->GetNumPatterns() : 0);
}

int GanGraphicsObjectData::PixelWidth(
    const GraphicsObject& rendering_properties) {
  if (current_set_ != -1 && current_frame_ != -1) {
    const Frame& frame = animation_sets.at(current_set_).at(current_frame_);
    const int pattern = FramePattern(frame.pattern);
    if (pattern >= 0) {
      const Surface::GrpRect& rect = image_->GetPattern(pattern);
      return int(rendering_properties.GetWidthScaleFactor() *
                 rect.rect.width());
    }
  }

  return 0;
}

int GanGraphicsObjectData::PixelHeight(
    const GraphicsObject& rendering_properties) {
  if (current_set_ != -1 && current_frame_ != -1) {
    const Frame& frame = animation_sets.at(current_set_).at(current_frame_);
    const int pattern = FramePattern(frame.pattern);
    if (pattern >= 0) {
      const Surface::GrpRect& rect = image_->GetPattern(pattern);
      return int(rendering_properties.GetHeightScaleFactor() *
                 rect.rect.height());
    }
  }

  return 0;
}

GraphicsObjectData* GanGraphicsObjectData::Clone() const {
  return new GanGraphicsObjectData(*this);
}

void GanGraphicsObjectData::Execute(RLMachine& machine) {
  if (!CanAdvanceAnimation(time_at_last_frame_change_) || current_frame_ < 0) return;
  const unsigned int now = system_.event().GetTicks();
  const unsigned int elapsed = now - time_at_last_frame_change_;
  unsigned int remaining = elapsed;
  const bool done = AdvanceGanFrames(animation_sets.at(current_set_),
                                     loops_animation(), current_frame_, remaining);
  if (remaining == elapsed) return;
  time_at_last_frame_change_ = now - remaining;
  system_.graphics().MarkScreenAsDirty(GUT_DISPLAY_OBJ);
  if (done) EndAnimation();  // AFTER_CLEAR may delete this.
}

void GanGraphicsObjectData::LoopAnimation() { current_frame_ = 0; }

std::shared_ptr<const Surface> GanGraphicsObjectData::CurrentSurface(
    const GraphicsObject& go) {
  if (current_set_ != -1 && current_frame_ != -1) {
    const Frame& frame = animation_sets.at(current_set_).at(current_frame_);

    if (FramePattern(frame.pattern) >= 0) {
      // We are currently rendering an animation AND the current frame says to
      // render something to the screen.
      return image_;
    }
    // 动画帧明确要求「这一帧什么都不画」。
    return std::shared_ptr<const Surface>();
  }

  // **没有在播动画时，真引擎仍然把它当普通 g00 对象显示**（GAN 只是行为/动画脚本，
  // 真正上屏的是 g00 图像）。这里以前返回空 -> 对象被静默跳过：
  // LBEX 小游戏的左视窗角色（`objOfFileGan(205, 40+i, "PT_YAA00", ...)`）就是这样
  // 「对象存在、vis=1、但转储里连 Rendering 行都没有」。真机对照：PC 上同一时刻
  // 「启动动画」的标志位 `intD[1000+i*36+26]` 同样是 0，人物却照常显示。
  return image_;
}

Rect GanGraphicsObjectData::SrcRect(const GraphicsObject& go) {
  // 取证（diag: patno_trace=1）：gan 对象取源矩形——`current_set_/current_frame_`
  // 都 != -1 时用 gan 帧的 pattern，否则退回 `objPattNo`。猫咪（PT_YLA*）走这里，
  // 用来判断「gan 有没有在跑 / 退回的 patt 是多少」。
  // 只看猫咪（PT_YLA*）与球（PT_BALL*）相关的 gan，避免被别的资源刷爆。
  const bool gan_interesting =
      gan_filename_.find("YLA") != std::string::npos ||
      img_filename_.find("YLA") != std::string::npos ||
      gan_filename_.find("BALL") != std::string::npos;
  if (rlvm_android::LbPatNoTraceWanted() && gan_interesting) {
    static std::set<std::string> seen;
    {
      std::ostringstream key;
      key << gan_filename_ << '|' << img_filename_ << '|' << current_set_ << '|'
          << current_frame_ << '|' << go.GetPattNo();
      if (seen.insert(key.str()).second) {
        std::ostringstream oss;
        oss << "[gan-src] " << gan_filename_ << " img=" << img_filename_
            << " set=" << current_set_ << " frame=" << current_frame_
            << " patt=" << go.GetPattNo()
            << " branch=" << ((current_set_ != -1 && current_frame_ != -1) ? "gan" : "patt");
        rlvm_android::AppendAppLogLine(oss.str());
      }
    }
  }

  if (current_set_ != -1 && current_frame_ != -1) {
    const Frame& frame = animation_sets.at(current_set_).at(current_frame_);
    const int pattern = FramePattern(frame.pattern);
    if (pattern >= 0) {
      return image_->GetPattern(pattern).rect;
    }
    return Rect();
  }
  return image_->GetPattern(go.GetPattNo()).rect;
}

Point GanGraphicsObjectData::DstOrigin(const GraphicsObject& go) {
  if (current_set_ != -1 && current_frame_ != -1) {
    const Frame& frame = animation_sets.at(current_set_).at(current_frame_);
    const int pattern = FramePattern(frame.pattern);
    if (has_pattern_offset_ && pattern >= 0 && !go.origin_x() && !go.origin_y()) {
      const auto& rect = image_->GetPattern(pattern);
      return Point(rect.originX, rect.originY) - Size(frame.x, frame.y);
    }
    return GraphicsObjectData::DstOrigin(go) - Size(frame.x, frame.y);
  }
  return GraphicsObjectData::DstOrigin(go);
}

int GanGraphicsObjectData::GetRenderingAlpha(const GraphicsObject& go,
                                             const GraphicsObject* parent) {
  if (current_set_ != -1 && current_frame_ != -1) {
    const Frame& frame = animation_sets.at(current_set_).at(current_frame_);
    if (FramePattern(frame.pattern) >= 0) {
      // Calculate the combination of our frame alpha with the current object
      // alpha.
      float parent_alpha = parent ? (parent->GetComputedAlpha() / 255.0f) : 1;
      return int(((frame.alpha / 255.0f) * (go.GetComputedAlpha() / 255.0f) *
                  parent_alpha) *
                 255);
    }
  }
  // 静态图案也必须跟随父对象淡入淡出。
  return GraphicsObjectData::GetRenderingAlpha(go, parent);
}

void GanGraphicsObjectData::ObjectInfo(std::ostream& tree) {
  tree << "  GAN file: " << gan_filename_ << " (Using image: " << img_filename_
       << ")";
  // 诊断：Gan 对象「存在且 vis=1 却不出现在渲染列表」时，问题一定在
  //   CurrentSurface()：它要求 current_set_/current_frame_ 都已设定、且该帧 pattern != -1。
  // 这里把这三项直接打出来（sets=载入的动画集合数，cur=当前集合/帧，patt0=集合 0 首帧的图案号）。
  tree << " sets=" << animation_sets.size() << " cur=" << current_set_ << "/"
       << current_frame_;
  size_t n0 = animation_sets.empty() ? 0 : animation_sets[0].size();
  if (has_pattern_offset_) tree << " offset=" << pattern_offset_;
  tree << " set0frames=" << n0;
  if (n0) tree << " patt0=" << animation_sets[0][0].pattern;
  tree << endl;
}

void GanGraphicsObjectData::PlaySet(int set) {
  // Reject the command before it can leave a broken index for rendering.
  if (set < 0 || static_cast<size_t>(set) >= animation_sets.size() ||
      animation_sets[set].empty()) {
    throw rlvm::Exception("Invalid GAN set " + std::to_string(set) +
                          " in " + gan_filename_);
  }
  set_is_currently_playing(true);
  current_set_ = set;
  current_frame_ = 0;
  time_at_last_frame_change_ = system_.event().GetTicks();
  system_.graphics().MarkScreenAsDirty(GUT_DISPLAY_OBJ);
}

template <class Archive>
void GanGraphicsObjectData::load(Archive& ar, unsigned int version) {
  ar& boost::serialization::base_object<GraphicsObjectData>(*this) &
      gan_filename_ & img_filename_ & current_set_ & current_frame_ &
      time_at_last_frame_change_;

  LoadGANData();

  // Saving |time_at_last_frame_change_| as part of the format is obviously a
  // mistake, but is now baked into the file format. Ask the clock for a more
  // suitable value.
  if (current_set_ < 0 || static_cast<size_t>(current_set_) >= animation_sets.size() ||
      current_frame_ < 0 ||
      static_cast<size_t>(current_frame_) >= animation_sets[current_set_].size()) {
    current_set_ = current_frame_ = -1;
    set_is_currently_playing(false);
  } else {
    time_at_last_frame_change_ = system_.event().GetTicks();
    system_.graphics().MarkScreenAsDirty(GUT_DISPLAY_OBJ);
  }
}

template <class Archive>
void GanGraphicsObjectData::save(Archive& ar, unsigned int version) const {
  ar& boost::serialization::base_object<GraphicsObjectData>(*this) &
      gan_filename_ & img_filename_ & current_set_ & current_frame_ &
      time_at_last_frame_change_;
}

// -----------------------------------------------------------------------

// Explicit instantiations for text archives (since we hide the
// implementation)

template void GanGraphicsObjectData::save<boost::archive::text_oarchive>(
    boost::archive::text_oarchive& ar,
    unsigned int version) const;

template void GanGraphicsObjectData::load<boost::archive::text_iarchive>(
    boost::archive::text_iarchive& ar,
    unsigned int version);

// -----------------------------------------------------------------------

BOOST_CLASS_EXPORT(GanGraphicsObjectData);
