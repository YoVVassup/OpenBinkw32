# =============================================================================
# copy_if_exists.cmake - copy a build artefact only if this configuration
# produced one, and do nothing (successfully) when it did not.
#
# Used for binkw32.pdb. Every configuration emits debug info today (Release
# carries /Zi + /DEBUG, see the openbinkw32 flags in the top-level CMakeLists),
# but a plain `cmake -E copy_if_different` fails its POST_BUILD step as soon as
# one configuration stops producing a PDB - a stale PDB left by an older tree
# hid exactly that until the file disappeared.
#
# Usage: cmake -DSRC=<file> -DDST=<destination file> -P copy_if_exists.cmake
# =============================================================================

if(EXISTS "${SRC}")
    file(COPY_FILE "${SRC}" "${DST}" ONLY_IF_DIFFERENT)
endif()
