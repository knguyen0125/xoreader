/* XOReader: with XO_EXTERNAL_EXPAT the host firmware (CrossPoint) supplies
 * expat; compiling a second copy would duplicate the XML_* symbols. */
#ifndef XO_EXTERNAL_EXPAT
#include "../../third_party/expat/xmlrole.c"
#endif
