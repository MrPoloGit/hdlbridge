entity counter is
    port (
        clk : in std_logic;
        rst : in std_logic;
        count : out std_logic_vector(3 downto 0)
    );
end entity counter;

architecture rtl of counter is
    signal count_i : std_logic_vector(3 downto 0);
begin
    -- The clock edge is the *outer* condition, with the reset check
    -- nested inside it. Unlike the "if rst then .. elsif rising_edge(clk)
    -- then .." idiom (also supported, see tests/vhdl/corpus/counter.vhd),
    -- every tool -- including GHDL's own synthesis path -- agrees this
    -- form is synchronous reset; see docs/CHECKLIST.md M2 for why that
    -- distinction matters for this equivalence check specifically.
    process (clk) is
    begin
        if rising_edge(clk) then
            if rst = '1' then
                count_i <= (others => '0');
            else
                count_i <= std_logic_vector(unsigned(count_i) + 1);
            end if;
        end if;
    end process;

    count <= count_i;
end architecture rtl;
