def native_object(config):
    """Locate the one actual native array, never guess a diagnostic alias."""
    found = [name for name in config.sections() if config[name].get('type') == 'PactMlcCache']
    assert len(found) == 1, ('expected one native encoded store', found)
    return found[0]


def native_clock_period(config,native):
    domain=config[native]['clk_domain']
    assert config[domain]['type']=='SrcClockDomain', ('unsupported derived clock',domain)
    period=int(config[domain]['clock']);assert period>0
    return period
