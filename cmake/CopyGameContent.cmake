file(COPY "${SOURCE_DATA}/" DESTINATION "${OUTPUT_DATA}"
     PATTERN "Cache" EXCLUDE PATTERN "Saves" EXCLUDE PATTERN "world.catalog" EXCLUDE)
configure_file("${SOURCE_DATA}/world.catalog" "${OUTPUT_DATA}/world.catalog" COPYONLY)
file(MAKE_DIRECTORY "${OUTPUT_DATA}/WorldMonitor")
configure_file("${MONITOR_HTML}" "${OUTPUT_DATA}/WorldMonitor/monitor.html" COPYONLY)
