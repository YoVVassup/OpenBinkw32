# =============================================================================
# copy_if_exists.cmake - copy a build artefact only if this configuration
# produced one, and do nothing (successfully) when it did not.
#
# Used for binkw32.pdb. The PDB only exists in configurations that emit debug
# info (Debug, RelWithDebInfo, every ASan build); Release links with
# GenerateDebugInformation=false, so a plain `cmake -E copy_if_different` of it
# fails the POST_BUILD step on a clean Release tree.
#
# Usage: cmake -DSRC=<file> -DDST=<destination file> -P copy_if_exists.cmake
# =============================================================================

if(EXISTS "${SRC}")
    file(COPY_FILE "${SRC}" "${DST}" ONLY_IF_DIFFERENT)
endif()
