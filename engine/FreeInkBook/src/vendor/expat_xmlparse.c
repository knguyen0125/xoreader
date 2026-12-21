/* XOReader: with XO_EXTERNAL_EXPAT the host firmware (CrossPoint) supplies
 * expat; compiling a second copy would duplicate the XML_* symbols. */
#ifndef XO_EXTERNAL_EXPAT
/* Compiles the vendored expat parser core. Configuration lives in
 * third_party/expat/expat_config.h. */
#include "../../third_party/expat/xmlparse.c"
#endif
