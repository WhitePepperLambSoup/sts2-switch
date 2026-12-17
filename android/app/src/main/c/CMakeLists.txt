cmake_minimum_required(VERSION 3.22)
project(sts2env C)
add_library(sts2env SHARED env.c)
target_link_options(sts2env PRIVATE -Wl,-z,max-page-size=16384)
