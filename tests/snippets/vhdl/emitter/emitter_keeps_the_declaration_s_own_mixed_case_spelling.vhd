entity MyCounter is
  port (ClkIn : in std_logic;
        CountOut : out std_logic_vector(3 downto 0));
end MyCounter;
architecture RTL of MyCounter is
  signal CountReg : std_logic_vector(3 downto 0) := (others => '0');
begin
  CountOut <= CountReg;
  process (ClkIn)
  begin
    if rising_edge(ClkIn) then
      CountReg <= CountReg + 1;
    end if;
  end process;
end RTL;
