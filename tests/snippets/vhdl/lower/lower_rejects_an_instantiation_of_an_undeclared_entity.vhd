entity top is end top;
architecture rtl of top is
begin
  u1 : entity work.sub port map (q => open);
end rtl;
