# Sample programs. adaptpreview is self-contained and only needs the lcms2
# library plus the math library.

adaptpreview_sources = files(
  'adaptpreview.c',
)

adaptpreview_exe = executable(
  'adaptpreview',
  adaptpreview_sources,
  dependencies: [liblcms2_dep, m_dep],
  install: true,
)
