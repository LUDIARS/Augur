augur_add_unit(support
  SOURCES collate.cpp error.cpp files.cpp ids.cpp js_parse.cpp js_text.cpp steps.cpp zod.cpp
  LINK Lapilli::core OpenSSL::Crypto)
augur_add_test(support collate)
augur_add_test(support files)
augur_add_test(support ids)
augur_add_test(support js_parse)
augur_add_test(support js_text)
augur_add_test(support zod)
