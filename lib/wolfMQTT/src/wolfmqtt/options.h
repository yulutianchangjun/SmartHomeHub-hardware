/* Project-local wolfMQTT build options (derived from wolfmqtt/options.h.in).
 *
 * SmartHomeHub uses the plaintext MQTT 5.0 client subset of wolfMQTT v2.2.0.
 * TLS is intentionally not enabled in this firmware build.
 */
#ifndef WOLFMQTT_OPTIONS_H
#define WOLFMQTT_OPTIONS_H

#ifndef WOLFMQTT_V5
#define WOLFMQTT_V5
#endif

#endif /* WOLFMQTT_OPTIONS_H */
