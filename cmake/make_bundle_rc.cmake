# Generates the resource script that embeds the runtime asset archive into the
# executable. The archive hash is written into the script as a comment, so the
# resource file changes whenever the archive changes and MSVC recompiles it.
if(NOT DEFINED ZIP_FILE OR NOT DEFINED RC_FILE OR NOT DEFINED RC_ID)
    message(FATAL_ERROR "make_bundle_rc.cmake requires ZIP_FILE, RC_FILE and RC_ID")
endif()

file(SHA256 "${ZIP_FILE}" ZIP_HASH)
string(REPLACE "/" "\\" ZIP_WIN "${ZIP_FILE}")

file(WRITE "${RC_FILE}"
"// Generated file : embeds the runtime assets archive into the executable.\n"
"// archive sha256 : ${ZIP_HASH}\n"
"${RC_ID} RCDATA \"${ZIP_WIN}\"\n")
