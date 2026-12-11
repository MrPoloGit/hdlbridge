entity assert_demo is
    port (
        clk : in  std_logic;
        a   : in  std_logic;
        b   : in  std_logic;
        y   : out std_logic
    );
end entity assert_demo;

architecture rtl of assert_demo is
begin
    -- A concurrent assertion: re-checked whenever anything it reads
    -- changes, same as a combinational process.
    assert a = '1' or b = '1' report "a or b must be high" severity warning;

    process (clk) is
    begin
        if rising_edge(clk) then
            assert a /= b report "a and b should differ" severity note;
            y <= a and b;
        end if;
    end process;
end architecture rtl;
