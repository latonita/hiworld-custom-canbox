/* ============================================================================
 * settings.hpp -- head-unit commands 0x1B / 0x6F / 0x9A / 0xF2 turned into
 * outgoing CAN shadow frames, one handler per run-time platform.
 * Namespace logic::settings. Spec: ANALYSIS.md Appendix A.1.
 * ==========================================================================*/

#ifndef SETTINGS_HPP
#define SETTINGS_HPP

namespace logic {
namespace settings {

void handlePlatform3();   /* 0x0800C220 */
void handlePlatform5();   /* 0x0800C82C */
void handlePlatform6();   /* 0x0800C680 */

}  // namespace settings
}  // namespace logic

#endif /* SETTINGS_HPP */
