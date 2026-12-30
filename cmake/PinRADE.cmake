# Run in the freedv-backend source directory (FetchContent PATCH_COMMAND):
# build the RADE revision that Horizon 1.0 was built with, not "main".
set(FILE cmake/BuildRADE.cmake)
set(PIN 79e3374f1cebd8bbccf037243c7f6d83b1ebac14)
file(READ ${FILE} text)
string(REPLACE "GIT_TAG main" "GIT_TAG ${PIN}" text "${text}")
if(NOT text MATCHES "GIT_TAG ${PIN}")
    message(FATAL_ERROR "Could not pin RADE in ${FILE}")
endif()
file(WRITE ${FILE} "${text}")
