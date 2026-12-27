/* SPDX-License-Identifier: GPL-2.0-only */
/* Model the CCF and regulator calls, execute the real transition and unwind. */
#undef readl
#define DEFINE_MUTEX(name) int name
#define DIV_ROUND_UP(a,b) (((a)+(b)-1)/(b))
#define max(a,b) ((a) > (b) ? (a) : (b))
#define max3(a,b,c) max(max(a,b),c)
#define min(a,b) ((a) < (b) ? (a) : (b))
#define IS_ERR(v) false
#define PTR_ERR(v) (-EIO)
#define clk_is_match(a,b) ((a) == (b))
#define clk_get_parent(c) ((c)->parent)
#define clk_round_rate(c, r) (r)
#define usleep_range(a,b) ((void)0)
#define regmap_read_bypassed(m,r,v) (*(v) = regs[r], 0)
#define regulator_get_regmap(s) pmic
#define regulator_get_voltage(s) ((s)->uv)
#define S2MPS16_REG_L8CTRL 0
#define S2MPS16_REG_B4CTRL2 1
#define S2MPS16_REG_LDO8_DVS 2
#define readl(addr) (*(u32 *)(addr))
#define readl_poll_timeout(p,r,ok,a,b) ((r) = readl(p), (ok) ? 0 : -ETIMEDOUT)
#define devfreq_recommended_opp(d,f,x) ((struct dev_pm_opp *)(f))
#define dev_pm_opp_get_freq(p) (*(unsigned long *)(p))
#define dev_pm_opp_put(p) ((void)0)

struct regulator { int uv; };
struct clk { struct clk *parent; u32 con, hz; };
static struct clk muxes[NCLK], divs[NCLK], parent[NCLK][8], mfc[3];
static struct regulator supplies[3];
static unsigned int regs[3], cmu[0x800 / 4];
static bool scale_voltage = true;
static unsigned int sram_writes;
static int fail_next;

static int regulator_get_hardware_vsel_register(struct regulator *s, u32 *r, u32 *mask)
{
	*r = s == ldo8 ? 0 : 1;
	*mask = s == ldo8 ? 63 : 255;
	return 0;
}

static int regulator_set_voltage(struct regulator *s, int uv, int max_uv)
{
	assert(uv == max_uv && (s == ldo8 || s == buck4));
	if (s == ldo8)
		sram_writes++;
	s->uv = uv;
	regs[s != ldo8] = (uv - 300000) / (s == ldo8 ? 25000 : 6250);
	assert(ldo8->uv >= max(800000, buck4->uv) + 50000);
	return 0;
}

static unsigned long clk_get_rate(struct clk *c)
{
	if (!c->parent)
		return c->hz;
	if (c->con >= 0x3b8)
		return DIV_ROUND_UP(clk_get_rate(c->parent), cmu[c->con/4]+1);
	return clk_get_rate(c->parent);
}

static int clk_set_rate(struct clk *c, unsigned long hz)
{
	if (fail_next == 1) {
		fail_next = 0;
		return -EIO;
	}
	cmu[c->con / 4] = DIV_ROUND_UP(clk_get_rate(c->parent), hz) - 1;
	return 0;
}

static int clk_set_parent(struct clk *c, struct clk *p)
{
	int idx = 0;

	if (fail_next == 2) {
		fail_next = 0;
		return -EIO;
	}
	if (c == &mfc[0])
		idx = p == &mfc[2];
	else
		idx = p - parent[c - muxes];
	c->parent = p;
	cmu[c->con / 4] = BIT(21) | (idx << 12);
	cmu[(c->con + 0x300) / 4] = BIT(idx) << 12;
	return 0;
}

#include "int.inc"

static void check_int(void)
{
	top = cmu;
	buck4 = &supplies[0];
	buck5 = &supplies[1];
	ldo8 = &supplies[2];
	buck5->uv = 675000;
	asv.version = 8;
	asv.thr = 800000;
	asv.delta = 50000;
	regs[2] = 0xaa;
	cmu[0x180/4] = BIT(29);
	mfc_mux = &mfc[0];
	mfc_mux->con = 0x210;
	mfc_parent[0] = &mfc[1];
	mfc_parent[1] = &mfc[2];
	clk_set_parent(mfc_mux, mfc_parent[1]);
	for (int i = 0; i < NCLK; i++) {
		cmux[i] = &muxes[i];
		cdiv[i] = &divs[i];
		cmux[i]->con = members[i].con;
		cdiv[i]->con = members[i].div;
		cdiv[i]->parent = cmux[i];
		for (int j = 0; j < HERO_INT_OPPS; j++) {
			source[j][i] = &parent[i][src[j][i]];
			source[j][i]->hz = frequencies[i][src[j][i]];
			assert(source[j][i]->hz);
		}
		clk_set_parent(cmux[i], source[0][i]);
		cmu[members[i].div/4] = ratio[0][i];
	}
	full_int = true;
	int count = 0;
	for (int mode = 0; mode < 2; mode++) {
		int_cold = mode;
		assert(!set_int_voltage(0, false));
		assert(!ready_uv() && !verify_clocks(0));
		for (int i = 0; i < HERO_INT_OPPS; i++) {
			for (int j = 0; j < HERO_INT_OPPS; j++) {
				unsigned long from = int_opp_hz(true, i);
				unsigned long to = int_opp_hz(true, j);

				assert(!int_target(NULL, &from, 0) && int_row == i);
				sram_writes = 0;
				assert(!int_target(NULL, &to, 0) && int_row == j);
				assert(sram_writes == (i != j && (!i || !j)));
				assert(!verify_clocks(j) && !verify_int_voltage(j));
				assert(buck4->uv == asv.interconnect[j] + 25000 * mode);
				count += i != j;
			}
		}
		assert(!restore_int());
	}
	int_cold = false;
	assert(!set_int_voltage(0, true));
	unsigned long request = 200000000;
	int_floor = 255000;
	assert(int_target(NULL, &request, 0) == -ERANGE);
	int_floor = 0;
	bus3_in_use = true;
	request = 660000000;
	assert(int_target(NULL, &request, 0) == -EBUSY);
	bus3_in_use = false;
	for (int fault = 1; fault <= 2; fault++) {
		fail_next = fault;
		request = 200000000;
		assert(int_target(NULL, &request, 0) < 0);
		assert(!dirty && !int_row && !verify_clocks(0) && !ready_uv());
	}
	full_int = false;
	request = INT_LOW;
	assert(!int_target(NULL, &request, 0) && int_row == 10 && buck4->uv == 725000);
	assert(!restore_int());
	printf("PASS %d INT changes, hot/cold, QoS, BUS3 conflict, rollback, legacy\n", count);
}
