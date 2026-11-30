file(COPY "${SOURCE_DATA}/" DESTINATION "${OUTPUT_DATA}"
     PATTERN "Cache" EXCLUDE PATTERN "Saves" EXCLUDE PATTERN "world.catalog" EXCLUDE)
configure_file("${SOURCE_DATA}/world.catalog" "${OUTPUT_DATA}/world.catalog" COPYONLY)
