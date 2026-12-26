// Linked with 2 MB segment alignment, as srcds's x86-64 branch is: a hole is left between its segments

class GmxHolesProbe
{
public:
	virtual ~GmxHolesProbe() = default;
	virtual int Value() const { return 1; }
};

extern "C" __attribute__((visibility("default"))) GmxHolesProbe* GmxHolesProbeInstance()
{
	static GmxHolesProbe probe;
	return &probe;
}
