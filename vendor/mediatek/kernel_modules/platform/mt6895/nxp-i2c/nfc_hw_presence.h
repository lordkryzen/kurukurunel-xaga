/* SPDX-License-Identifier: GPL-2.0 */
#ifndef NFC_HW_PRESENCE_H
#define NFC_HW_PRESENCE_H

enum nfc_hw_presence { NFC_HW_UNKNOWN, NFC_HW_PRESENT, NFC_HW_ABSENT };

struct nfc_hw_observation {
	enum nfc_hw_presence state;
	bool powered, acknowledged, uncertain, qualified;
	unsigned int nacks, epochs, sequence;
	u64 powered_at, qualified_at;
};

static inline void nfc_hw_power(struct nfc_hw_observation *s, bool on, u64 now)
{
	if (on && !s->powered) {
		s->powered_at = now;
		s->nacks = 0;
		s->qualified = false;
	}
	s->powered = on;
}

static inline void nfc_hw_transfer(struct nfc_hw_observation *s, int ret,
				 bool valid_response, u64 now)
{
	if (s->state == NFC_HW_PRESENT)
		return;
	if (ret > 0) {
		s->acknowledged = true;
		s->nacks = 0;
		if (valid_response) {
			s->state = NFC_HW_PRESENT;
			s->sequence++;
		} else if (s->state == NFC_HW_ABSENT) {
			s->state = NFC_HW_UNKNOWN;
			s->sequence++;
		}
		return;
	}
	if (!s->powered)
		return;
	if (ret != -ENXIO) {
		/* A controller/bus error cannot establish physical absence. */
		s->uncertain = true;
		s->nacks = 0;
		if (s->state == NFC_HW_ABSENT) {
			s->state = NFC_HW_UNKNOWN;
			s->sequence++;
		}
		return;
	}
	if (now - s->powered_at < 250)
		return;
	if (s->acknowledged || s->uncertain || s->qualified)
		return;
	if (++s->nacks < 3)
		return;
	s->qualified = true;
	if (!s->epochs) {
		s->epochs = 1;
		s->qualified_at = now;
		return;
	}
	if (now - s->qualified_at < 1000)
		return;
	s->epochs = 2;
	s->qualified_at = now;
	s->state = NFC_HW_ABSENT;
	s->sequence++;
}
#endif
