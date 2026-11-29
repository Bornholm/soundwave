# Rejoue une course enregistrée et compare le résultat à celui attendu.
# EMULATOR : Wine, quand les tests d'une version Windows tournent sous Linux.
execute_process(COMMAND ${EMULATOR} ${VERIFY} ${REPLAY} ${PARTITION} OUTPUT_VARIABLE got RESULT_VARIABLE code)
file(READ ${EXPECTED} expected)
string(REPLACE "\r" "" got "${got}")
if(NOT code EQUAL 0 OR NOT got STREQUAL expected)
  message(FATAL_ERROR "Résultat rejoué différent :\n${got}\nattendu :\n${expected}")
endif()
