LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE    := PoliceHideAndSeek
LOCAL_SRC_FILES := main.cpp
LOCAL_CPPFLAGS  := -std=c++17 -O2 -Wall -Wno-unused-function -mfloat-abi=softfp
LOCAL_LDLIBS    := -llog
include $(BUILD_SHARED_LIBRARY)
